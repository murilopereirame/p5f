# Fetch the sources that are missing: the git submodules, and the sources
# that p2f-lib itself needs (mbedTLS, cJSON; its own script gets them).
# Included first by every Makefile that compiles them. A submodule that is
# already there is left alone, so you can try another commit in it. Paths
# are relative to the repository root.
DEPS_FILES := p2f-lib/Makefile third_party/font8x8/font8x8_basic.h \
              third_party/lwip/src/Filelists.mk \
              third_party/wireguard-lwip/src/wireguard.c \
              p2f-lib/third_party/mbedtls/library/aes.c \
              p2f-lib/third_party/cJSON/cJSON.c
DEPS_MISSING := $(strip $(foreach f,$(DEPS_FILES),$(if $(wildcard $(f)),,$(f))))

ifneq ($(MAKECMDGOALS),clean)
ifneq ($(DEPS_MISSING),)
# make builds this file, then starts again and sees the fetched sources.
include build/deps-fetched.mk
endif
DEPS_MOVED := $(shell git submodule status 2>/dev/null | sed -n 's/^+[0-9a-f]* \([^ ]*\).*/\1/p')
ifneq ($(DEPS_MOVED),)
$(info note: not at the commit this repository pins: $(DEPS_MOVED) ("git submodule update" resets))
endif
endif

build/deps-fetched.mk: FORCE
	for m in $$(git submodule status | sed -n 's/^-[0-9a-f]* //p'); do git submodule update --init $$m || exit 1; done
	p2f-lib/scripts/fetch_deps.sh
	@for f in $(DEPS_FILES); do test -f $$f || { echo "still missing after the fetch: $$f"; exit 1; }; done
	@mkdir -p $(dir $@)
	@touch $@

.PHONY: FORCE
FORCE:
