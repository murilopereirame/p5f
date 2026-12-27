# Run the streamed install's buffers on this machine: `make -C tests/stream`.
# The small STREAM_MEMORY makes the threads fight for the buffers.
CC ?= cc

.PHONY: test
test: ../../build/test-stream
	./$<

../../build/test-stream: test.c ../../src/stream.c ../../src/stream.h
	@mkdir -p $(@D)
	$(CC) -O1 -g -fsanitize=address,undefined -Wall -Wextra -DSTREAM_MEMORY=1572864 \
		-I../../src -I../../p2f-lib/include -o $@ test.c ../../src/stream.c -lpthread
