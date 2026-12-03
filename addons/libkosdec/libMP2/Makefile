.DEFAULT_GOAL := sh4
SH_CC ?= kos-cc
SH_AR ?= sh-elf-ar
HOST_CC ?= cc
SH_CFLAGS ?= -O2
HOST_CFLAGS ?= -O2
BUILD ?= .build
PREFIX ?= $(KOS_BASE)/addons
SHZ_ROOT ?= ../../libsh4zam/upstream

FLAGS = -std=gnu17 -Wall -Wextra -Werror -fno-fast-math -fno-lto -ffp-contract=off -Iinclude
SOURCES = src/mp2.c src/stream.c
PUBLIC = include/kosdec/mp2.h include/kosdec/mp2_stream.h
HEADERS = $(PUBLIC) src/tables.h src/mp2_internal.h
OBJECTS = $(patsubst src/%.c,$(BUILD)/sh4/%.o,$(SOURCES))

.PHONY: sh4 test sanitize install clean
sh4: $(BUILD)/sh4/libMP2.a
$(BUILD)/sh4/%.o: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SH_CC) $(SH_CFLAGS) $(FLAGS) -isystem $(SHZ_ROOT)/include -MD -MP -c $< -o $@

$(BUILD)/sh4/libMP2.a: $(OBJECTS)
	$(SH_AR) rcs $@ $^

install: sh4
	mkdir -p $(PREFIX)/include/kosdec $(PREFIX)/lib/dreamcast
	cp $(PUBLIC) $(PREFIX)/include/kosdec/
	cp $(BUILD)/sh4/libMP2.a $(PREFIX)/lib/dreamcast/

$(BUILD)/host/mp2-test: tests/mp2.c $(SOURCES) $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(FLAGS) $< $(SOURCES) -o $@

test: $(BUILD)/host/mp2-test
	$(BUILD)/host/mp2-test

sanitize:
	$(MAKE) test BUILD=$(BUILD)/sanitize HOST_CC='$(HOST_CC)' \
	    HOST_CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer'

clean:
	rm -rf $(BUILD)

-include $(OBJECTS:.o=.d)
