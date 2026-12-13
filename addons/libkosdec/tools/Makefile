.DEFAULT_GOAL := all
HOST_CC ?= cc
HOST_CFLAGS ?= -O2
BUILD ?= .build
SHZ_INCLUDE ?= ../../libsh4zam/upstream/include
STRICT = -std=gnu17 -Wall -Wextra -Werror -fno-fast-math -ffp-contract=off -fno-lto
SOURCES = adxcheck.c ../libADX/src/decoder.c ../libADX/src/adx_math.c ../libADX/src/adx_setup.c
HEADERS = ../libADX/include/kosdec/adx.h ../libADX/src/adx_math.h ../libADX/src/adx_filter.h ../libADX/src/adx_setup_table.h ../libADX/src/adx_rounded_setup_table.h $(SHZ_INCLUDE)/sh4zam/shz_cdefs.h
FLAGS = $(STRICT) -I../libADX/include -isystem $(SHZ_INCLUDE) -DMEDIA_ADX_MATH_HOST_TEST

.PHONY: all test sanitize clean
all: $(BUILD)/adxcheck
$(BUILD)/adxcheck: $(SOURCES) $(HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(FLAGS) $(SOURCES) -lm -o $@
$(BUILD)/sanitize/adxcheck: $(SOURCES) $(HEADERS) Makefile
	mkdir -p $(@D)
	$(HOST_CC) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer $(FLAGS) $(SOURCES) -lm -o $@
test: $(BUILD)/adxcheck
	python3 test_adxcheck.py $(BUILD)/adxcheck
sanitize: $(BUILD)/sanitize/adxcheck
	python3 test_adxcheck.py $(BUILD)/sanitize/adxcheck
# Offline movie authoring is optional. Neither compiler runs on Dreamcast.
HOST_CXX ?= c++
HOST_CXXFLAGS ?= -O2
.PHONY: tm2x-tools tm2x-test tm2x-sanitize
tm2x-tools: $(BUILD)/dk4enc $(BUILD)/tm2xenc
$(BUILD)/dk4enc: dk4enc.c ../libDuck/src/quantizer.h Makefile
	mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(STRICT) $< -o $@
$(BUILD)/tm2xenc: tm2xenc.cpp Makefile
	mkdir -p $(@D)
	$(HOST_CXX) $(HOST_CXXFLAGS) -std=c++17 -Wall -Wextra -Werror -fno-fast-math -ffp-contract=off $< -o $@
tm2x-test: tm2x-tools
	$(MAKE) -C ../libTM2X example BUILD=$(abspath $(BUILD))/reader HOST_CC='$(HOST_CC)' HOST_CFLAGS='$(HOST_CFLAGS)'
	python3 test_tm2x.py $(BUILD)
tm2x-sanitize:
	$(MAKE) tm2x-test BUILD=$(BUILD)/sanitize \
	    HOST_CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer' \
	    HOST_CXXFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer'

clean:
	rm -rf $(BUILD)
