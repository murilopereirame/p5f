# The app (src/, wg/) for Linux with a scripted controller, for the tests.
# Run from the repository root: make -f tests/host/Makefile
.DEFAULT_GOAL := all
include deps.mk
include wg/wg.mk

CC      ?= cc
# Each OUT is a console of its own: its data folder and its ports.
OUT     ?= build/host-test
PORTS   ?= 18790
LIBP2F  := p2f-lib/build/host/libp2f.a
APP_DIR := $(CURDIR)/$(OUT)/data
CFLAGS  := -D_GNU_SOURCE -O2 -g -Wall -Wno-unused-parameter -Wno-format-truncation -pthread \
           -Isrc -isystem third_party/stb $(WG_INC) -Ip2f-lib/include \
           -Ip2f-lib/third_party/cJSON \
           -DAPP_DIR='"$(APP_DIR)"' -DP5F_VERSION='"test"' \
           -DSTREAM_MEMORY=8000000 -DBACKGROUND_ELF='"$(OUT)/p5f-background"' \
           -DIPC_PORT=$(PORTS) -DLOADER_PORT='($(PORTS)+1)' -DWEBSRV_PORT='($(PORTS)+2)' \
           -DWEB_PORT='($(PORTS)+3)' -DAFTER_DELAY=2 \
           -DTITLE_DIRS='"$(CURDIR)/$(OUT)/titles"'
BOTH    := $(WG_SRC) src/after.c src/config.c src/engine.c src/ipc.c src/mounts.c src/pkg.c src/retry.c src/stream.c src/titles.c \
           tests/host/os_host.c tests/host/install_host.c tests/host/power_host.c
APP     := src/app.c src/backend.c src/fonts.c src/gfx.c src/launch.c src/meta.c
objs     = $(patsubst %.c,$(OUT)/%.o,$(1))

$(OUT)/p5f: $(call objs,$(APP) $(BOTH)) $(LIBP2F)
	$(CC) -pthread -o $@ $^ -lm

$(OUT)/p5f-background: $(call objs,src/background.c src/commands.c src/listener.c src/web.c $(BOTH)) $(LIBP2F)
	$(CC) -pthread -o $@ $^ -lm

$(OUT)/src/launch.o: $(OUT)/p5f-background
$(OUT)/src/web.o: assets/web/index.html

all: $(OUT)/p5f
.PHONY: all

$(LIBP2F): FORCE
	$(MAKE) -C p2f-lib build/host/libp2f.a

$(OUT)/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w -c -o $@ $<

$(OUT)/%.o: %.c $(wildcard src/*.h wg/*.h)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<
