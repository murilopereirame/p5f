CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Werror

test: test_tile
	./test_tile

test_tile: test_tile.c ../../ps5/tile.c ../../ps5/tile.h
	$(CC) $(CFLAGS) -I../../ps5 -o $@ test_tile.c ../../ps5/tile.c

clean:
	rm -f test_tile

.PHONY: test clean
