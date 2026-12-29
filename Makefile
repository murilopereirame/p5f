# P5F: the PS5 app for peer-to-file (ps5-payload-sdk).
#   export PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk
#   make            -> P5F.zip       # unpack in /data/homebrew on the PS5
#                      p5f-background.elf  # its background part, for an autoloader
#   make test                        # tests on this computer (no SDK needed)
#   make deploy PS5_HOST=<ip>        # copy it to the PS5 over FTP
#
# make fetches the submodules it needs (deps.mk).
#
# The download client is p2f-lib, a git submodule in p2f-lib/. Its sources
# (with mbedTLS and cJSON) are compiled here with the PS5 SDK. The library
# has no console code: ps5/platform_ps5.c has the hooks it needs.

VERSION     := 1.03

.DEFAULT_GOAL := all
include deps.mk

BUILD       := build/ps5
P2FLIB      := p2f-lib
CJSON       := $(P2FLIB)/third_party/cJSON
APPDIR      := $(BUILD)/P5F
BACKGROUND  := $(BUILD)/p5f-background.elf

include wg/wg.mk

P2F_SRC     := $(wildcard $(P2FLIB)/src/*.c) \
               $(P2FLIB)/third_party/cJSON/cJSON.c \
               $(wildcard $(P2FLIB)/third_party/mbedtls/library/*.c)
P2F_INC     := -I$(P2FLIB)/include -I$(P2FLIB)/src \
               -I$(P2FLIB)/third_party/mbedtls/include -I$(P2FLIB)/third_party/cJSON
P2F_DEFS    := -DMBEDTLS_CONFIG_FILE='"p2f_mbedtls_config.h"' \
               -DP2F_VERSION='"$(shell cat $(P2FLIB)/VERSION 2>/dev/null)"'

# In both programs: the app and its background part.
BOTH_SRC    := src/after.c src/config.c src/engine.c src/ipc.c src/mounts.c src/pkg.c src/retry.c src/stream.c src/titles.c \
               ps5/install_ps5.c ps5/platform_ps5.c ps5/power_ps5.c ps5/system_ps5.c $(WG_SRC)
APP_SRC     := src/app.c src/backend.c src/fonts.c src/gfx.c src/launch.c src/meta.c \
               ps5/os_ps5.c ps5/tile.c
BOTH_OBJS   := $(patsubst %.c,$(BUILD)/%.o,$(BOTH_SRC))
APP_OBJS    := $(patsubst %.c,$(BUILD)/%.o,$(APP_SRC))
BG_OBJS     := $(patsubst %.c,$(BUILD)/%.o,src/background.c src/commands.c src/listener.c src/web.c)
OBJS        := $(BOTH_OBJS) $(APP_OBJS) $(BG_OBJS)
P2F_OBJS    := $(patsubst %.c,$(BUILD)/%.o,$(P2F_SRC))

PS5_CC      := $(PS5_PAYLOAD_SDK)/bin/prospero-clang
CFLAGS      := -O2 -MMD -MP
APP_CFLAGS  := $(CFLAGS) -Wall -Isrc -Ips5 -I$(P2FLIB)/include -I$(CJSON) -isystem third_party/stb $(WG_INC) \
               -DP5F_VERSION='"$(VERSION)"' -DSTREAM_MEMORY=268435456 \
               -DBUILD_ID_H='"$(CURDIR)/$(BUILD)/build-id.h"' -DBACKGROUND_ELF='"$(BACKGROUND)"'
P2F_CFLAGS  := $(CFLAGS) $(P2F_INC) $(P2F_DEFS)
BG_LIBS     := -lSceUserService -lSceSystemService -lSceNet -lSceNetCtl
LIBS        := -lSceVideoOut -lScePad $(BG_LIBS)

all: P5F.zip p5f-background.elf

# /data/homebrew/P5F/ as the Homebrew Launcher (websrv) wants it.
P5F.zip: $(APPDIR)/eboot.elf $(APPDIR)/sce_sys/icon0.png
	rm -f $@
	cd $(BUILD) && zip -qr $(CURDIR)/$@ P5F

$(APPDIR)/sce_sys/icon0.png: assets/icon0.png
	@mkdir -p $(dir $@)
	cp $< $@

# The app carries the background part inside it and starts it. The file on its
# own is for an autoloader.
p5f-background.elf: $(BACKGROUND)
	cp $< $@

$(BACKGROUND): $(BG_OBJS) $(BOTH_OBJS) $(P2F_OBJS)
	@mkdir -p $(dir $@)
	$(PS5_CC) -o $@ $^ $(BG_LIBS)

$(APPDIR)/eboot.elf: $(APP_OBJS) $(BOTH_OBJS) $(P2F_OBJS)
	@mkdir -p $(dir $@)
	$(PS5_CC) -o $@ $^ $(LIBS)

$(OBJS) $(P2F_OBJS): | check

check:
	@test -x "$(PS5_CC)" || { echo "Set PS5_PAYLOAD_SDK to the ps5-payload-sdk folder"; exit 1; }

# The font files are part of the program.
$(BUILD)/src/fonts.o: $(wildcard assets/fonts/*.ttf)

$(BUILD)/src/launch.o: $(BACKGROUND)
$(BUILD)/src/web.o: assets/web/index.html assets/icon0.png $(wildcard assets/fonts/*.ttf)

# The version is on the screen and in the log: rebuild when it changes.
$(BUILD)/src/app.o $(BUILD)/src/background.o $(BUILD)/src/web.o: Makefile

# A background part from another build is replaced when the app starts. They
# know each other by this checksum of the source.
BUILD_ID    := $(VERSION)-$(shell (cat Makefile assets/web/index.html $(sort $(wildcard src/*.[ch] ps5/*.[ch] wg/*.[ch])); git -C $(P2FLIB) rev-parse HEAD) 2>/dev/null | cksum | cut -d' ' -f1)
$(BUILD)/src/ipc.o: $(BUILD)/build-id.h
$(BUILD)/build-id.h: FORCE
	@mkdir -p $(dir $@)
	@grep -qs '"$(BUILD_ID)"' $@ || echo '#define BUILD_ID "$(BUILD_ID)"' > $@

$(BUILD)/$(P2FLIB)/third_party/%.o: $(P2FLIB)/third_party/%.c
	@mkdir -p $(dir $@)
	$(PS5_CC) $(P2F_CFLAGS) -w -c -o $@ $<

$(BUILD)/$(P2FLIB)/%.o: $(P2FLIB)/%.c $(P2FLIB)/VERSION
	@mkdir -p $(dir $@)
	$(PS5_CC) $(P2F_CFLAGS) -Wall -c -o $@ $<

$(BUILD)/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(PS5_CC) $(APP_CFLAGS) -w -c -o $@ $<

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(PS5_CC) $(APP_CFLAGS) -c -o $@ $<

-include $(OBJS:.o=.d) $(P2F_OBJS:.o=.d)

# Copy the app to the PS5 over FTP (an FTP payload must be running there).
PS5_FTP_PORT ?= 2121
deploy: $(APPDIR)/eboot.elf $(APPDIR)/sce_sys/icon0.png
	@test -n "$(PS5_HOST)" || { echo "Set PS5_HOST to the address of the PS5"; exit 1; }
	curl -sS --fail --ftp-create-dirs -T $(APPDIR)/eboot.elf ftp://$(PS5_HOST):$(PS5_FTP_PORT)/data/homebrew/P5F/eboot.elf
	curl -sS --fail --ftp-create-dirs -T $(APPDIR)/sce_sys/icon0.png ftp://$(PS5_HOST):$(PS5_FTP_PORT)/data/homebrew/P5F/sce_sys/icon0.png

test:
	$(MAKE) -C tests/retry
	$(MAKE) -C tests/tile
	$(MAKE) -C tests/stream
	tests/host/run.sh
	tests/host/background.sh

clean:
	rm -rf build P5F.zip p5f-background.elf

.PHONY: all check deploy test clean
