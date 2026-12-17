# Explicit opt-in. No change to ordinary KOSdec builds.
BUILD ?= .build/native
HOST_CC ?= cc
HOST_FLAGS ?= -O3
HOST_LZ4 ?= -llz4
SH_CC ?= kos-cc
SH_AR ?= sh-elf-ar
SH_CFLAGS ?= -O2
VQDIR = ../../libvq
BASE = -std=gnu17 -Wall -Wextra -Werror -Iinclude -fno-fast-math -ffp-contract=off
HOST = $(HOST_CC) $(BASE) $(HOST_FLAGS) $(CPPFLAGS)
HEADERS = $(wildcard src/*.h include/kosdec/*.h tools/*.h)
ARCHIVE = $(BUILD)/libKVX.a
.PHONY: host test sanitize sh4 example vq
host: $(BUILD)/kvxenc $(BUILD)/kvxcheck
vq:
	$(MAKE) -C $(VQDIR) libvq.a
$(BUILD)/kvxenc: tools/kvxenc.c $(HEADERS) Makefile vq
	@mkdir -p $(@D)
	$(HOST) -I$(VQDIR) $< $(VQDIR)/libvq.a $(HOST_LZ4) -lm -o $@
$(BUILD)/kvxcheck: tools/kvxcheck.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(HOST) $< $(HOST_LZ4) -o $@

sh4: $(ARCHIVE)
$(BUILD)/%.o: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SH_CC) $(SH_CFLAGS) $(BASE) -I$(KOS_BASE)/addons/include -c $< -o $@
$(ARCHIVE): $(BUILD)/player.o $(BUILD)/disc.o
	$(SH_AR) rcs $@.new $^
	mv $@.new $@
example: sh4
	$(SH_CC) $(SH_CFLAGS) $(BASE) examples/play.c $(ARCHIVE) $(KOS_BASE)/addons/lib/dreamcast/liblz4.a -o $(BUILD)/play.elf

test: host $(BUILD)/kvxbank
	python3 tests/bank.py $(BUILD)/kvxbank
	$(HOST) tests/check.c $(HOST_LZ4) -o $(BUILD)/test
	$(BUILD)/test
	python3 tests/test.py $(BUILD)

sanitize:
	$(MAKE) test BUILD=$(BUILD)/sanitize HOST_FLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer"

# Banked audio variant; never mix the two player archives.
SOUND = ../../../kernel/arch/dreamcast/sound
BANK_FLAGS = -DKVX_BANKED -DKOS_GDSTREAM_FINITE -I$(SOUND) -I$(KOS_BASE)/addons/include
.PHONY: banked
banked: $(BUILD)/kvxbank $(BUILD)/play-banked.elf
$(BUILD)/kvxbank: tools/kvxbank.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(HOST) $< $(HOST_LZ4) -o $@
$(BUILD)/banked/%.o: src/%.c $(HEADERS) $(SOUND)/snd_gdstream_finite.h Makefile
	@mkdir -p $(@D)
	$(SH_CC) $(SH_CFLAGS) $(BASE) $(BANK_FLAGS) -c $< -o $@
$(BUILD)/banked/snd_gdstream.o: $(SOUND)/snd_gdstream.c $(SOUND)/snd_gdstream_finite.h $(SOUND)/snd_gdstream_finite.inc Makefile
	@mkdir -p $(@D)
	$(SH_CC) $(SH_CFLAGS) $(BASE) $(BANK_FLAGS) -c $< -o $@
$(BUILD)/libKVX-banked.a: $(BUILD)/banked/player.o $(BUILD)/banked/disc.o $(BUILD)/banked/snd_gdstream.o
	$(SH_AR) rcs $@.new $^
	mv $@.new $@
$(BUILD)/play-banked.elf: examples/play.c $(BUILD)/libKVX-banked.a
	$(SH_CC) $(SH_CFLAGS) $(BASE) $(BANK_FLAGS) $^ $(KOS_BASE)/addons/lib/dreamcast/liblz4.a -Wl,-Map,$@.map -o $@
