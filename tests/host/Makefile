# The app (src/, wg/) for Linux with a scripted controller, for the tests.
# Run from the repository root: make -f tests/host/Makefile
.DEFAULT_GOAL := build/host-test/p5f
include deps.mk
include wg/wg.mk

CC      ?= cc
OUT     := build/host-test
LIBP2F  := p2f-lib/build/host/libp2f.a
APP_DIR := $(CURDIR)/$(OUT)/data
CFLAGS  := -O2 -g -Wall -Wno-unused-parameter -Wno-format-truncation -pthread \
           -Isrc -isystem third_party/stb $(WG_INC) -Ip2f-lib/include \
           -Ip2f-lib/third_party/cJSON \
           -DAPP_DIR='"$(APP_DIR)"' -DP5F_VERSION='"test"' \
           -DSTREAM_MEMORY=8000000
OBJS    := $(patsubst %.c,$(OUT)/%.o,$(WG_SRC) src/app.c src/fonts.c src/gfx.c src/meta.c src/pkg.c src/retry.c src/stream.c \
               tests/host/os_host.c tests/host/install_host.c)

$(OUT)/p5f: $(OBJS) $(LIBP2F)
	$(CC) -pthread -o $@ $^ -lm

$(LIBP2F): FORCE
	$(MAKE) -C p2f-lib build/host/libp2f.a

$(OUT)/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w -c -o $@ $<

$(OUT)/%.o: %.c $(wildcard src/*.h wg/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
