.DEFAULT_GOAL := sh4
SH_CC ?= kos-cc
SH_AR ?= sh-elf-ar
HOST_CC ?= cc
DUCK_ROOT ?= ../libDuck
AFS_ROOT ?= ../libAFS
SHZ_ROOT ?= ../../libsh4zam/upstream
BUILD ?= .build
# Tune only picture reconstruction. Explicit SH_CFLAGS still win.
ifeq ($(origin SH_CFLAGS),undefined)
$(BUILD)/sh4/tm2x.o: private SH_CFLAGS := -O3
endif
SH_CFLAGS ?= -O2
HOST_CFLAGS ?= -O2
PREFIX ?= $(KOS_BASE)/addons
FLAGS = -std=gnu17 -Wall -Wextra -Werror -fno-fast-math -ffp-contract=off -fno-lto \
    -Iinclude -I$(DUCK_ROOT)/include -I$(AFS_ROOT)/include
SOURCES = src/tm2x.c src/avi.c src/afs.c
PUBLIC = include/kosdec/tm2x.h include/kosdec/tm2x_avi.h include/kosdec/tm2x_player.h include/kosdec/tm2x_afs.h include/kosdec/tm2x_disc.h
HEADERS = $(PUBLIC) src/audio.h src/input.h src/picture.h $(DUCK_ROOT)/include/kosdec/duck.h $(AFS_ROOT)/include/kosdec/afs.h $(DUCK_ROOT)/src/quantizer.h
HOST_SOURCES = $(SOURCES) $(DUCK_ROOT)/src/duck.c $(AFS_ROOT)/src/afs.c
OBJECTS = $(patsubst src/%.c,$(BUILD)/sh4/%.o,$(SOURCES) src/player.c src/disc.c)
DEPS = $(abspath $(BUILD))/deps
DUCK_ARCHIVE ?= $(DEPS)/duck/sh4/libDuck.a
AFS_ARCHIVE ?= $(DEPS)/afs/sh4/libAFS.a
ARCHIVE = $(BUILD)/sh4/libTM2X.a

.PHONY: sh4 example example-sh4 test sanitize install clean
sh4: $(ARCHIVE)
$(BUILD)/sh4/%.o: src/%.c $(PUBLIC) Makefile
	@mkdir -p $(@D)
	$(SH_CC) $(SH_CFLAGS) $(FLAGS) -isystem $(SHZ_ROOT)/include -MD -MP -c $< -o $@

$(ARCHIVE): $(OBJECTS)
	$(SH_AR) rcs $@.new $^
	mv $@.new $@

install: sh4
	mkdir -p $(PREFIX)/include/kosdec $(PREFIX)/lib/dreamcast
	cp $(PUBLIC) $(PREFIX)/include/kosdec/
	cp $(ARCHIVE) $(PREFIX)/lib/dreamcast/

$(BUILD)/host/test: tests/test.c tests/include/dc/fs_iso9660.h src/disc.c $(HOST_SOURCES) $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(FLAGS) -Itests/include $< src/disc.c $(HOST_SOURCES) -o $@

$(BUILD)/host/decode: examples/decode.c $(HOST_SOURCES) $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(FLAGS) $< $(HOST_SOURCES) -o $@

example: $(BUILD)/host/decode
example-sh4: $(BUILD)/sh4/decode.elf $(BUILD)/sh4/play.elf $(BUILD)/sh4/play-afs.elf
$(DEPS)/duck/sh4/libDuck.a: $(DUCK_ROOT)/src/duck.c $(DUCK_ROOT)/include/kosdec/duck.h $(DUCK_ROOT)/Makefile $(DUCK_ROOT)/src/quantizer.h
	$(MAKE) -C $(DUCK_ROOT) sh4 BUILD=$(DEPS)/duck
$(DEPS)/afs/sh4/libAFS.a: $(AFS_ROOT)/src/afs.c $(AFS_ROOT)/include/kosdec/afs.h $(AFS_ROOT)/Makefile
	$(MAKE) -C $(AFS_ROOT) sh4 BUILD=$(DEPS)/afs
$(BUILD)/sh4/%.elf: examples/%.c $(ARCHIVE) $(DUCK_ARCHIVE) $(HEADERS) Makefile
	$(SH_CC) $(SH_CFLAGS) $(FLAGS) $< $(ARCHIVE) $(DUCK_ARCHIVE) -o $@
$(BUILD)/sh4/play-afs.elf: examples/play.c $(ARCHIVE) $(DUCK_ARCHIVE) $(AFS_ARCHIVE) $(HEADERS) Makefile
	$(SH_CC) $(SH_CFLAGS) $(FLAGS) -DTM2X_AFS $< $(ARCHIVE) $(DUCK_ARCHIVE) $(AFS_ARCHIVE) -o $@

test: $(BUILD)/host/test example
	$(BUILD)/host/test

sanitize:
	$(MAKE) test BUILD=$(BUILD)/sanitize HOST_CC='$(HOST_CC)' \
	    HOST_CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer'

clean:
	rm -rf $(BUILD)

-include $(OBJECTS:.o=.d)
