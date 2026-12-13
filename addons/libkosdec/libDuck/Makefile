.DEFAULT_GOAL := sh4
SH_CC ?= kos-cc
SH_AR ?= sh-elf-ar
HOST_CC ?= cc
BUILD ?= .build
# The table-based predictor favors -O2 for stereo DK4. Preserve overrides.
ifeq ($(origin SH_CFLAGS),undefined)
$(BUILD)/sh4/duck.o: private SH_CFLAGS := -O2
endif
SH_CFLAGS ?= -O3
HOST_CFLAGS ?= -O2
PREFIX ?= $(KOS_BASE)/addons
FLAGS = -std=gnu17 -Wall -Wextra -Werror -fno-fast-math -ffp-contract=off -fno-lto -Iinclude
HEADER = include/kosdec/duck.h
ARCHIVE = $(BUILD)/sh4/libDuck.a

.PHONY: sh4 install test example example-sh4 sanitize clean
sh4: $(ARCHIVE)
$(BUILD)/sh4/duck.o: src/duck.c $(HEADER) Makefile src/quantizer.h
	@mkdir -p $(@D)
	$(SH_CC) $(SH_CFLAGS) $(FLAGS) -c $< -o $@

$(ARCHIVE): $(BUILD)/sh4/duck.o
	$(SH_AR) rcs $@ $^

install: sh4
	mkdir -p $(PREFIX)/include/kosdec $(PREFIX)/lib/dreamcast
	cp $(HEADER) $(PREFIX)/include/kosdec/
	cp $(ARCHIVE) $(PREFIX)/lib/dreamcast/

example-sh4: $(BUILD)/sh4/decode.elf
$(BUILD)/sh4/decode.elf: examples/decode.c $(ARCHIVE) Makefile
	$(SH_CC) $(SH_CFLAGS) $(FLAGS) $< $(ARCHIVE) -o $@

example: $(BUILD)/host/decode
$(BUILD)/host/decode: examples/decode.c src/duck.c $(HEADER) Makefile src/quantizer.h
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(FLAGS) $< src/duck.c -o $@

$(BUILD)/host/test: tests/test.c src/duck.c $(HEADER) Makefile src/quantizer.h
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(FLAGS) $< src/duck.c -o $@

test: $(BUILD)/host/test example
	$(BUILD)/host/test

sanitize:
	$(MAKE) test BUILD=$(BUILD)/sanitize HOST_CC='$(HOST_CC)' \
	    HOST_CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer'

clean:
	rm -rf $(BUILD)
