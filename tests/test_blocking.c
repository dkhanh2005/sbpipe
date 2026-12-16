
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>

#define DEVICE "/dev/sbpipe0"
#define CAPACITY 128

struct task {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int started;
    int done;
    ssize_t result;
    int error;
    char data[4];
    size_t write_len;
};

static void mark_started(struct task *t)
{
    pthread_mutex_lock(&t->lock);
    t->started = 1;
    pthread_cond_broadcast(&t->cond);
    pthread_mutex_unlock(&t->lock);
}

static void finish(struct task *t, ssize_t result, int error)
{
    pthread_mutex_lock(&t->lock);
    t->started = 1;
    t->done = 1;
    t->result = result;
    t->error = error;
    pthread_cond_broadcast(&t->cond);
    pthread_mutex_unlock(&t->lock);
}

static void wait_started(struct task *t)
{
    pthread_mutex_lock(&t->lock);

    while (!t->started)
        pthread_cond_wait(&t->cond, &t->lock);

    pthread_mutex_unlock(&t->lock);
}

static int is_done(struct task *t)
{
    int done;

    pthread_mutex_lock(&t->lock);
    done = t->done;
    pthread_mutex_unlock(&t->lock);

    return done;
}

static void *reader_thread(void *arg)
{
    struct task *t = arg;

    int fd = open(DEVICE, O_RDONLY);
    if (fd < 0) {
        finish(t, -1, errno);
        return NULL;
    }

    mark_started(t);

    ssize_t n = read(fd, t->data, 4);
    int err = n < 0 ? errno : 0;

    close(fd);
    finish(t, n, err);

    return NULL;
}

static void *writer_thread(void *arg)
{
    struct task *t = arg;

    int fd = open(DEVICE, O_WRONLY);
    if (fd < 0) {
        finish(t, -1, errno);
        return NULL;
    }

    mark_started(t);

    char data[64];
    memset(data, 'X', sizeof(data));

    size_t len = t->write_len ? t->write_len : 1;

    ssize_t n = write(fd, data, len);

    int err = n < 0 ? errno : 0;

    close(fd);
    finish(t, n, err);

    return NULL;
}

static int write_device(const char *data, size_t len)
{
    int fd = open(DEVICE, O_WRONLY);
    if (fd < 0)
        return -1;

    size_t done = 0;

    while (done < len) {
        ssize_t n = write(fd, data + done, len - done);

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0) {
            close(fd);
            return -1;
        }

        done += n;
    }

    close(fd);
    return 0;
}

static int read_device(char *buf, size_t len)
{
    int fd = open(DEVICE, O_RDONLY);
    if (fd < 0)
        return -1;

    size_t done = 0;

    while (done < len) {
        ssize_t n = read(fd, buf + done, len - done);

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0) {
            close(fd);
            return -1;
        }

        done += n;
    }

    close(fd);
    return 0;
}

static int drain_device(void)
{
    char buf[256];

    int fd = open(DEVICE, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return -1;

    while (1) {
        ssize_t n = read(fd, buf, sizeof(buf));

        if (n > 0)
            continue;

        if (n < 0 && errno == EINTR)
            continue;

        if (n < 0 && errno == EAGAIN)
            break;

        if (n == 0)
            break;

        close(fd);
        return -1;
    }

    close(fd);
    return 0;
}

static void init_task(struct task *t)
{
    memset(t, 0, sizeof(*t));
    pthread_mutex_init(&t->lock, NULL);
    pthread_cond_init(&t->cond, NULL);
}

static void destroy_task(struct task *t)
{
    pthread_mutex_destroy(&t->lock);
    pthread_cond_destroy(&t->cond);
}

static void signal_handler(int sig)
{
    (void)sig;
}

int main(void)
{
    pthread_t thread;
    struct task t;
    char buf[CAPACITY];

    /* Test 1: Blocking Read */

    if (drain_device() < 0) {
        perror("drain");
        return 1;
    }

    int wfd = open(DEVICE, O_WRONLY);
    if (wfd < 0) {
        perror("open writer");
        return 1;
    }

    init_task(&t);

    pthread_create(&thread, NULL, reader_thread, &t);

    wait_started(&t);
    sleep(1);

    if (is_done(&t)) {
        printf("Blocking Read: FAIL (did not wait)\n");
        pthread_join(thread, NULL);
        destroy_task(&t);
        return 1;
    }

    printf("Blocking Read: BLOCKED as expected\n");

    if (write_device("READ", 4) < 0) {
        perror("write");
        return 1;
    }

    close(wfd);
    pthread_join(thread, NULL);

    if (t.result != 4 || memcmp(t.data, "READ", 4) != 0) {
        printf("Blocking Read wakeup: FAIL\n");
        return 1;
    }

    printf("Blocking Read wakeup: PASS\n");
    destroy_task(&t);

    /* Test 2: Blocking Write */

    memset(buf, '0', sizeof(buf));

    if (write_device(buf, CAPACITY) < 0) {
        perror("fill buffer");
        return 1;
    }

    init_task(&t);

    pthread_create(&thread, NULL, writer_thread, &t);

    wait_started(&t);
    sleep(1);

    if (is_done(&t)) {
        printf("Blocking Write: FAIL (did not wait)\n");
        pthread_join(thread, NULL);
        destroy_task(&t);
        return 1;
    }

    printf("Blocking Write: BLOCKED as expected\n");

    if (read_device(buf, 1) < 0) {
        perror("read");
        return 1;
    }

    pthread_join(thread, NULL);

    if (t.result != 1) {
        printf("Blocking Write wakeup: FAIL\n");
        return 1;
    }

    printf("Blocking Write wakeup: PASS\n");
    destroy_task(&t);

    /* Clean remaining data */

    if (read_device(buf, CAPACITY) < 0) {
        perror("drain remaining data");
        return 1;
    }

    /* Test 3: Blocking EOF */
    wfd = open(DEVICE, O_WRONLY);
    if (wfd < 0)
        return 1;

    init_task(&t);
    pthread_create(&thread, NULL, reader_thread, &t);

    wait_started(&t);
    sleep(1);

    if (is_done(&t)) {
        printf("Blocking EOF: FAIL (did not wait)\n");
        return 1;
    }

    close(wfd);
    pthread_join(thread, NULL);

    if (t.result != 0) {
        printf("Blocking EOF: FAIL\n");
        return 1;
    }

    destroy_task(&t);
    printf("Blocking EOF: PASS\n");

    /* Test 4: Signal interrupt */
    struct sigaction sa = {0};
    sa.sa_handler = signal_handler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;

    if (sigaction(SIGUSR1, &sa, NULL) < 0)
        return 1;

    wfd = open(DEVICE, O_WRONLY);
    if (wfd < 0)
        return 1;

    init_task(&t);
    pthread_create(&thread, NULL, reader_thread, &t);

    wait_started(&t);
    sleep(1);

    if (is_done(&t)) {
        printf("Signal interrupt: FAIL (did not wait)\n");
        return 1;
    }

    if (pthread_kill(thread, SIGUSR1) != 0)
        return 1;

    pthread_join(thread, NULL);
    close(wfd);

    if (t.result != -1 || t.error != EINTR) {
        printf("Signal interrupt: FAIL\n");
        return 1;
    }

    destroy_task(&t);
    printf("Signal interrupt: PASS\n");

    /* Test 5: Write signal interrupt */
    memset(buf, 'A', CAPACITY);

    if (write_device(buf, CAPACITY) < 0)
        return 1;

    init_task(&t);
    pthread_create(&thread, NULL, writer_thread, &t);

    wait_started(&t);
    sleep(1);

    if (is_done(&t)) {
        printf("Write signal: FAIL (did not wait)\n");
        return 1;
    }

    if (pthread_kill(thread, SIGUSR1) != 0)
        return 1;

    pthread_join(thread, NULL);

    if (t.result != -1 || t.error != EINTR) {
        printf("Write signal: FAIL\n");
        return 1;
    }

    destroy_task(&t);

    if (drain_device() < 0)
        return 1;

    printf("Write signal: PASS\n");

    /* Test 6: Atomic Write */
    memset(buf, 'A', CAPACITY);

    if (write_device(buf, 65) < 0)
        return 1;

    init_task(&t);
    t.write_len = 64;

    pthread_create(&thread, NULL, writer_thread, &t);

    wait_started(&t);
    sleep(1);

    if (is_done(&t)) {
        printf("Atomic Write: FAIL (did not wait)\n");
        return 1;
    }

    if (read_device(buf, 1) < 0 || buf[0] != 'A')
        return 1;

    pthread_join(thread, NULL);

    if (t.result != 64)
        return 1;

    destroy_task(&t);

    if (read_device(buf, CAPACITY) < 0)
        return 1;

    for (int i = 0; i < CAPACITY; i++) {
        if (buf[i] != (i < 64 ? 'A' : 'X')) {
            printf("Atomic Write: FAIL\n");
            return 1;
        }
    }

    printf("Atomic Write: PASS\n");

    printf("\nBLOCKING TEST: PASS\n");

    return 0;
}
