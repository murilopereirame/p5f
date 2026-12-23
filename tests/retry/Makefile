CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror

test: test_retry
	./test_retry

test_retry: test_retry.c ../../src/retry.c ../../src/retry.h
	$(CC) $(CFLAGS) -I../../src -o $@ test_retry.c ../../src/retry.c

clean:
	rm -f test_retry

.PHONY: test clean
