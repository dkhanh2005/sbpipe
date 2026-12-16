
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

#define DEVICE "/dev/sbpipe0"
#define CAPACITY 128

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

int main(void)
{
    char buf[CAPACITY];
    char result[CAPACITY];
    char byte;

    memset(buf, 'A', sizeof(buf));

    if (drain_device() < 0) {
        perror("drain");
        return 1;
    }

    /* Test 1: Non-blocking read on empty buffer */

    int fd = open(DEVICE, O_RDONLY | O_NONBLOCK);
    int wfd = open(DEVICE, O_WRONLY);

    if (wfd < 0)
        return 1;
    if (fd < 0) {
        perror("open read");
        return 1;
    }

    ssize_t n = read(fd, &byte, 1);

    if (n == -1 &&
        (errno == EAGAIN || errno == EWOULDBLOCK)) {
        printf("Non-blocking read: PASS\n");
    } else {
        printf("Non-blocking read: FAIL\n");
        close(fd);
        return 1;
    }

    close(wfd);

    if (read(fd, &byte, 1) != 0) {
        printf("Non-blocking EOF: FAIL\n");
        close(fd);
        return 1;
    }

    printf("Non-blocking EOF: PASS\n");

    close(fd);

    /* Test 2: Non-blocking write on full buffer */

    fd = open(DEVICE, O_WRONLY);
    if (fd < 0) {
        perror("open fill");
        return 1;
    }

    n = write(fd, buf, CAPACITY);
    close(fd);

    if (n != CAPACITY) {
        printf("Fill buffer: FAIL\n");
        return 1;
    }

    fd = open(DEVICE, O_WRONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("open nonblock write");
        return 1;
    }

    n = write(fd, "X", 1);

    if (n == -1 &&
        (errno == EAGAIN || errno == EWOULDBLOCK)) {
        printf("Non-blocking write: PASS\n");
    } else {
        printf("Non-blocking write: FAIL\n");
        close(fd);
        return 1;
    }

    close(fd);

    if (drain_device() < 0)
        return 1;

    /* Test 3: Partial non-blocking write */

    fd = open(DEVICE, O_WRONLY);
    if (fd < 0)
        return 1;

    n = write(fd, buf, 80);
    close(fd);

    if (n != 80)
        return 1;

    char large[100];
    memset(large, 'X', sizeof(large));

    fd = open(DEVICE, O_WRONLY | O_NONBLOCK);
    if (fd < 0)
        return 1;

    n = write(fd, large, sizeof(large));
    close(fd);

    if (n != 48) {
        printf("Partial write: FAIL (%zd)\n", n);
        return 1;
    }

    fd = open(DEVICE, O_RDONLY);
    if (fd < 0)
        return 1;

    size_t done = 0;

    while (done < CAPACITY) {
        ssize_t r = read(fd, result + done,
                         CAPACITY - done);

        if (r < 0 && errno == EINTR)
            continue;

        if (r <= 0) {
            close(fd);
            return 1;
        }

        done += r;
    }

    close(fd);

    if (memcmp(result, buf, 80) != 0 ||
        memcmp(result + 80, large, 48) != 0) {
        printf("Partial write data: FAIL\n");
        return 1;
    }

    printf("Partial non-blocking write: PASS\n");

    /* Test 4: Non-blocking atomic write */
    fd = open(DEVICE, O_RDWR | O_NONBLOCK);
    if (fd < 0)
        return 1;

    if (write(fd, buf, 65) != 65)
        return 1;

    errno = 0;
    if (write(fd, large, 64) != -1 || errno != EAGAIN) {
        printf("Non-blocking atomic write: FAIL\n");
        return 1;
    }

    if (read(fd, result, CAPACITY) != 65 ||
        memcmp(result, buf, 65) != 0) {
        printf("Atomic write data: FAIL\n");
        return 1;
    }

    close(fd);
    printf("Non-blocking atomic write: PASS\n");

    printf("\nNONBLOCK TEST: PASS\n");

    return 0;
}
