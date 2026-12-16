
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>

#define DEVICE "/dev/sbpipe0"
#define BLOCK_SIZE 64
#define NUM_WRITERS 4
#define NUM_READERS 4
#define DURATION 60
#define MAX_RECORDS 10000000

struct record {
    uint32_t writer_id;
    uint32_t seq;
    unsigned char payload[56];
};

_Static_assert(sizeof(struct record) == BLOCK_SIZE,
               "Invalid record size");

struct writer_arg {
    int fd;
    uint32_t id;
    uint32_t sent;
    int failed;
};

struct reader_arg {
    unsigned int received;
    int failed;
};

static double end_time;
static unsigned char seen[NUM_WRITERS][MAX_RECORDS];
static pthread_mutex_t seen_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_barrier_t start_barrier;

static double now(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return ts.tv_sec + ts.tv_nsec / 1e9;
}

static void make_record(struct record *r,
                        uint32_t id, uint32_t seq)
{
    r->writer_id = id;
    r->seq = seq;

    uint32_t x = seq * NUM_WRITERS + id + 1;

    for (size_t i = 0; i < sizeof(r->payload); i++) {
        x = x * 1664525u + 1013904223u;
        r->payload[i] = (unsigned char)(x >> 24);
    }
}

static int check_record(struct record *r)
{
    struct record expected;

    if (r->writer_id >= NUM_WRITERS ||
        r->seq >= MAX_RECORDS)
        return -1;

    make_record(&expected, r->writer_id, r->seq);

    if (memcmp(r, &expected, sizeof(*r)) != 0)
        return -1;

    pthread_mutex_lock(&seen_lock);

    int duplicate = seen[r->writer_id][r->seq];
    seen[r->writer_id][r->seq] = 1;

    pthread_mutex_unlock(&seen_lock);

    return duplicate ? -1 : 0;
}

static void *writer_thread(void *arg)
{
    struct writer_arg *a = arg;
    struct record block;

    int fd = a->fd;

    pthread_barrier_wait(&start_barrier);

    while (now() < end_time) {
        if (a->sent >= MAX_RECORDS) {
            a->failed = 1;
            break;
        }

        make_record(&block, a->id, a->sent);

        ssize_t n = write(fd, &block, sizeof(block));

        if (n < 0 && errno == EINTR)
            continue;

        if (n != BLOCK_SIZE) {
            fprintf(stderr, "Writer %u: write failed\n", a->id);
            a->failed = 1;
            break;
        }

        a->sent++;
    }

    close(fd);
    return NULL;
}

static int read_block(int fd, struct record *block)
{
    ssize_t n;

    do {
        n = read(fd, block, sizeof(*block));
    } while (n < 0 && errno == EINTR);

    if (n == 0)
        return 0;

    if (n != BLOCK_SIZE) {
        fprintf(stderr, "Invalid block size: %zd\n", n);
        return -1;
    }

    return 1;
}

static void *reader_thread(void *arg)
{
    struct reader_arg *a = arg;
    struct record block;

    int fd = open(DEVICE, O_RDONLY);
    pthread_barrier_wait(&start_barrier);

    if (fd < 0) {
        a->failed = 1;
        return NULL;
    }

    while (1) {
        int ret = read_block(fd, &block);

        if (ret == 0)
            break;

        if (ret < 0 || check_record(&block) < 0)
            a->failed = 1;
        else
            a->received++;
    }

    close(fd);
    return NULL;
}

int main(void)
{
    pthread_t writers[NUM_WRITERS];
    pthread_t readers[NUM_READERS];

    struct writer_arg args[NUM_WRITERS] = {0};
    struct reader_arg rargs[NUM_READERS] = {0};

    for (int i = 0; i < NUM_WRITERS; i++) {
        args[i].id = i;
        args[i].fd = open(DEVICE, O_WRONLY);

        if (args[i].fd < 0) {
            perror("open writer");
            return 1;
        }
    }

    if (pthread_barrier_init(&start_barrier, NULL,
                            NUM_WRITERS + NUM_READERS + 1) != 0)
        return 1;

    for (int i = 0; i < NUM_READERS; i++) {
        if (pthread_create(&readers[i], NULL,
                        reader_thread, &rargs[i]) != 0)
            return 1;
    }

    for (int i = 0; i < NUM_WRITERS; i++) {
        if (pthread_create(&writers[i], NULL,
                        writer_thread, &args[i]) != 0)
            return 1;
    }

    double start_time = now();
    end_time = start_time + DURATION;

    pthread_barrier_wait(&start_barrier);

    for (int i = 0; i < NUM_WRITERS; i++)
        pthread_join(writers[i], NULL);

    for (int i = 0; i < NUM_READERS; i++)
        pthread_join(readers[i], NULL);

    double elapsed = now() - start_time;

    int failed = 0;
    size_t total = 0;
    size_t missing = 0;
    size_t unexpected = 0;

    for (int i = 0; i < NUM_WRITERS; i++) {
        printf("Writer %d: %u blocks\n", i, args[i].sent);

        total += args[i].sent;

        if (args[i].failed || args[i].sent == 0)
            failed = 1;

        for (uint32_t j = 0; j < MAX_RECORDS; j++) {
            if (j < args[i].sent && !seen[i][j])
                missing++;

            if (j >= args[i].sent && seen[i][j])
                unexpected++;
        }
    }

    size_t received = 0;

    for (int i = 0; i < NUM_READERS; i++) {
        printf("Reader %d: %u blocks\n", i, rargs[i].received);

        received += rargs[i].received;

        if (rargs[i].failed || rargs[i].received == 0)
            failed = 1;
    }

    printf("Total received: %zu\n", received);

    if (received != total)
        failed = 1;

    printf("Duration: %.2f seconds\n", elapsed);
    printf("Total blocks: %zu\n", total);
    printf("Missing blocks: %zu\n", missing);
    printf("Unexpected blocks: %zu\n", unexpected);

    if (failed || missing || unexpected || elapsed < DURATION) {
        printf("STRESS TEST: FAIL\n");
        return 1;
    }

    printf("STRESS TEST: PASS\n");
    return 0;
}
