
CC = gcc
CFLAGS = -Wall -Wextra -O2

THREAD_TESTS = test_stress test_blocking test_poll
PLAIN_TESTS = test_basic test_nonblock

TESTS = $(THREAD_TESTS) $(PLAIN_TESTS)

.PHONY: all clean

all: $(TESTS)

$(THREAD_TESTS): %: %.c
	$(CC) $(CFLAGS) -pthread $< -o $@

$(PLAIN_TESTS): %: %.c
	$(CC) $(CFLAGS) $< -o $@

clean:
	rm -f $(TESTS)
