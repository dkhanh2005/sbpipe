
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <errno.h>
#include <time.h>

#define DEVICE "/dev/sbpipe0"
#define CAPACITY 128

struct worker_arg {
    int write_mode;
    ssize_t result;
    int error;
};

static void *worker(void *arg)
{
    struct worker_arg *a = arg;
    struct timespec delay = {0, 300000000};

    nanosleep(&delay, NULL);

    int fd = open(DEVICE,
                 a->write_mode ? O_WRONLY : O_RDONLY);

    if (fd < 0) {
        a->result = -1;
        a->error = errno;
        return NULL;
    }

    if (a->write_mode) {
        a->result = write(fd, "WAKE", 4);
    } else {
        char c;
        a->result = read(fd, &c, 1);
    }

    a->error = a->result < 0 ? errno : 0;

    close(fd);
    return NULL;
}

static int drain_device(void)
{
    char buf[CAPACITY];

    int fd = open(DEVICE, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return -1;

    while (1) {
        ssize_t n = read(fd, buf, sizeof(buf));

        if (n > 0)
            continue;

        if (n < 0 && errno == EINTR)
            continue;

        if (n < 0 &&
            (errno == EAGAIN || errno == EWOULDBLOCK))
            break;

        if (n == 0)
            break;

        close(fd);
        return -1;
    }

    close(fd);
    return 0;
}

static int check_state(int fd, int expect_read,
                       int expect_write)
{
    struct pollfd pfd = {
        .fd = fd,
        .events = POLLIN | POLLOUT
    };

    int ret = poll(&pfd, 1, 0);

    if (ret < 0) {
        perror("poll");
        return -1;
    }

    int can_read = !!(pfd.revents & POLLIN);
    int can_write = !!(pfd.revents & POLLOUT);

    return can_read == expect_read &&
           can_write == expect_write ? 0 : -1;
}

static int fill_device(void)
{
    char buf[CAPACITY];
    memset(buf, 'A', sizeof(buf));

    int fd = open(DEVICE, O_WRONLY);
    if (fd < 0)
        return -1;

    ssize_t n = write(fd, buf, sizeof(buf));
    close(fd);

    return n == CAPACITY ? 0 : -1;
}

int main(void)
{
    pthread_t thread;
    struct worker_arg arg;
    struct pollfd pfd;
    char buf[CAPACITY];

    if (drain_device() < 0)
        return 1;

    int fd = open(DEVICE, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    /* Test 1: Empty buffer */

    if (check_state(fd, 0, 1) < 0) {
        printf("Poll empty: FAIL\n");
        return 1;
    }

    printf("Poll empty: PASS\n");

    /* Test 2: Partially filled buffer */

    if (write(fd, "A", 1) != 1)
        return 1;

    if (check_state(fd, 1, 1) < 0) {
        printf("Poll partial: FAIL\n");
        return 1;
    }

    printf("Poll partial: PASS\n");

    /* Test 3: Full buffer */

    memset(buf, 'B', sizeof(buf) - 1);

    if (write(fd, buf, sizeof(buf) - 1) !=
        sizeof(buf) - 1)
        return 1;

    if (check_state(fd, 1, 0) < 0) {
        printf("Poll full: FAIL\n");
        return 1;
    }

    printf("Poll full: PASS\n");

    close(fd);
    drain_device();

    /* Test 4: Wake up reader waiting in poll */

    fd = open(DEVICE, O_RDONLY | O_NONBLOCK);
    if (fd < 0)
        return 1;

    pfd.fd = fd;
    pfd.events = POLLIN;
    pfd.revents = 0;

    arg.write_mode = 1;
    arg.result = -1;
    arg.error = 0;

    if (pthread_create(&thread, NULL, worker, &arg) != 0)
        return 1;

    int ret = poll(&pfd, 1, 3000);

    pthread_join(thread, NULL);

    if (ret <= 0 || !(pfd.revents & POLLIN) ||
        arg.result != 4) {
        printf("Poll reader wakeup: FAIL\n");
        close(fd);
        return 1;
    }

    if (read(fd, buf, 4) != 4 ||
        memcmp(buf, "WAKE", 4) != 0) {
        printf("Poll reader data: FAIL\n");
        close(fd);
        return 1;
    }

    printf("Poll reader wakeup: PASS\n");
    close(fd);

    /* Test 5: Wake up writer waiting in poll */

    if (fill_device() < 0)
        return 1;

    fd = open(DEVICE, O_WRONLY | O_NONBLOCK);
    if (fd < 0)
        return 1;

    pfd.fd = fd;
    pfd.events = POLLOUT;
    pfd.revents = 0;

    arg.write_mode = 0;
    arg.result = -1;
    arg.error = 0;

    if (pthread_create(&thread, NULL, worker, &arg) != 0)
        return 1;

    ret = poll(&pfd, 1, 3000);

    pthread_join(thread, NULL);

    if (ret <= 0 || !(pfd.revents & POLLOUT) ||
        arg.result != 1) {
        printf("Poll writer wakeup: FAIL\n");
        close(fd);
        return 1;
    }

    printf("Poll writer wakeup: PASS\n");

    close(fd);
    drain_device();

    printf("\nPOLL TEST: PASS\n");

    return 0;
}
