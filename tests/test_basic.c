
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/mman.h>

#define DEV0 "/dev/sbpipe0"
#define DEV1 "/dev/sbpipe1"

static int write_data(const char *device,
                      const char *data, size_t len)
{
    int fd = open(device, O_WRONLY);
    if (fd < 0) {
        perror("open for write");
        return -1;
    }

    ssize_t n;
    do {
        n = write(fd, data, len);
    } while (n < 0 && errno == EINTR);

    close(fd);

    if (n < 0) {
        perror("write");
        return -1;
    }

    if ((size_t)n != len) {
        fprintf(stderr, "Short write: %zd/%zu\n", n, len);
        return -1;
    }

    return 0;
}

static int read_data(const char *device,
                     char *buf, size_t len)
{
    int fd = open(device, O_RDONLY);
    if (fd < 0) {
        perror("open for read");
        return -1;
    }

    size_t done = 0;

    while (done < len) {
        ssize_t n = read(fd, buf + done, len - done);

        if (n < 0 && errno == EINTR)
            continue;

        if (n <= 0) {
            perror("read");
            close(fd);
            return -1;
        }

        done += n;
    }

    close(fd);
    return 0;
}

int main(void)
{
    char buf[16];

    /* Test 1: Basic read/write */
    const char *msg = "HELLO";

    if (write_data(DEV0, msg, 5) < 0)
        return 1;

    if (read_data(DEV0, buf, 5) < 0)
        return 1;

    if (memcmp(buf, msg, 5) != 0) {
        printf("Basic read/write: FAIL\n");
        return 1;
    }

    printf("Basic read/write: PASS\n");

    /* Test 2: FIFO order */
    if (write_data(DEV0, "ABC", 3) < 0 ||
        write_data(DEV0, "DEF", 3) < 0)
        return 1;

    if (read_data(DEV0, buf, 6) < 0)
        return 1;

    if (memcmp(buf, "ABCDEF", 6) != 0) {
        printf("FIFO: FAIL\n");
        return 1;
    }

    printf("FIFO: PASS\n");

    /* Test 3: Device independence */
    if (write_data(DEV0, "PIPE0", 5) < 0 ||
        write_data(DEV1, "PIPE1", 5) < 0)
        return 1;

    if (read_data(DEV1, buf, 5) < 0)
        return 1;

    if (memcmp(buf, "PIPE1", 5) != 0) {
        printf("Device 1: FAIL\n");
        return 1;
    }

    if (read_data(DEV0, buf, 5) < 0)
        return 1;

    if (memcmp(buf, "PIPE0", 5) != 0) {
        printf("Device 0: FAIL\n");
        return 1;
    }

    printf("Device independence: PASS\n");

    /* Test 4: EOF */
    int fd = open(DEV0, O_RDONLY);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);

    if (n != 0) {
        printf("EOF: FAIL\n");
        return 1;
    }

    printf("EOF: PASS\n");

    /* Test 5: No seeking */
    fd = open(DEV0, O_RDONLY);
    if (fd < 0) {
        perror("open");
        return 1;
    }

    errno = 0;
    if (lseek(fd, 0, SEEK_SET) != -1 || errno != ESPIPE) {
        printf("lseek: FAIL\n");
        close(fd);
        return 1;
    }

    close(fd);
    printf("lseek: PASS\n");

    /* Test 6: Ring buffer wrap-around */
    char data[128], result[128];

    for (int i = 0; i < 128; i++)
        data[i] = (char)i;

    for (int i = 0; i < 2; i++) {
        if (write_data(DEV0, data, 128) < 0 ||
            read_data(DEV0, result, 128) < 0 ||
            memcmp(data, result, 128) != 0) {
            printf("Wrap-around: FAIL\n");
            return 1;
        }

        if (write_data(DEV0, "X", 1) < 0 ||
            read_data(DEV0, buf, 1) < 0)
            return 1;
    }

    printf("Wrap-around: PASS\n");

    /* Test 7: Write EFAULT */
    long page = sysconf(_SC_PAGESIZE);
    if (page <= 0)
        return 1;

    char *mem = mmap(NULL, 2 * page,
                    PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);

    if (mem == MAP_FAILED)
        return 1;

    if (mprotect(mem + page, page, PROT_NONE) < 0)
        return 1;

    char *bad = mem + page - 2;
    memcpy(bad, "XY", 2);

    fd = open(DEV0, O_RDWR);
    if (fd < 0)
        return 1;

    if (write(fd, "SAFE", 4) != 4)
        return 1;

    errno = 0;
    if (write(fd, bad, 4) != -1 || errno != EFAULT) {
        printf("Write EFAULT: FAIL\n");
        return 1;
    }

    if (read(fd, buf, sizeof(buf)) != 4 ||
        memcmp(buf, "SAFE", 4) != 0) {
        printf("Buffer integrity: FAIL\n");
        return 1;
    }

    close(fd);
    printf("Write EFAULT: PASS\n");

    /* Test 8: Read EFAULT */
    fd = open(DEV0, O_RDWR);
    if (fd < 0)
        return 1;

    if (write(fd, "DATA", 4) != 4)
        return 1;

    errno = 0;
    if (read(fd, bad, 4) != -1 || errno != EFAULT) {
        printf("Read EFAULT: FAIL\n");
        return 1;
    }

    if (read(fd, buf, sizeof(buf)) != 4 ||
        memcmp(buf, "DATA", 4) != 0) {
        printf("Buffer integrity: FAIL\n");
        return 1;
    }

    close(fd);
    munmap(mem, 2 * page);

    printf("Read EFAULT: PASS\n");


    printf("\nBASIC TEST: PASS\n");

    return 0;
}
