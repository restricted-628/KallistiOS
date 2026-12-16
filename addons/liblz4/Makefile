# KallistiOS ##version##
#
# KOS build adapter for the pinned upstream LZ4 library
# Copyright (C) 2011-2020 Yann Collet
# Copyright (C) 2026 Joseph Black
#

TARGET = liblz4.a
.DEFAULT_GOAL := defaultall

LZ4_LIB = upstream/lib
LZ4_SH4ZAM_COPY ?= 0
LZ4_COPY_DIR = .build
ifeq ($(LZ4_SH4ZAM_COPY),1)
LZ4_COPY_DIR = .build/sh4zam
LZ4_COPY_FLAGS = -include sh4zam/shz_mem.h \
                 -DLZ4_memcpy=shz_memcpy -DLZ4_memmove=shz_memmove
else ifneq ($(LZ4_SH4ZAM_COPY),0)
$(error LZ4_SH4ZAM_COPY must be 0 or 1)
endif

LZ4_COPY_OBJS = $(LZ4_COPY_DIR)/lz4.o $(LZ4_COPY_DIR)/lz4hc.o
LZ4_OBJS = $(LZ4_COPY_DIR)/lz4.o .build/lz4frame.o \
           $(LZ4_COPY_DIR)/lz4hc.o .build/xxhash.o
OBJS = $(LZ4_OBJS) pvr_chunk_asset_lz4.o pvr_chunk_asset_lz4_service.o \
       lz4_block_service.o

ifeq ($(wildcard $(LZ4_LIB)/lz4.h),)
ifneq ($(MAKECMDGOALS),clean)
$(error LZ4 is missing. Run git submodule update --init addons/liblz4/upstream from the KOS root)
endif
endif

# Keep large one-shot compression contexts off the SH-4 stack. Applications
# still pay no heap cost until they create or use a frame compression context.
KOS_CFLAGS += $(KOS_CSTD) -Wextra -DLZ4F_HEAPMODE=1

# Separate portable and hook objects so switching modes relinks the right code.
$(LZ4_COPY_OBJS): $(LZ4_COPY_DIR)/%.o: $(LZ4_LIB)/%.c
	mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) $(LZ4_COPY_FLAGS) -MD -MP -c $< -o $@

# Write build outputs to the addon directory, outside the upstream checkout.
.build/%.o: $(LZ4_LIB)/%.c
	mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

pvr_chunk_asset_lz4.o: $(LZ4_LIB)/lz4frame.h $(LZ4_LIB)/lz4.h

LOCAL_CLEAN = $(LZ4_OBJS:.o=.d) \
              .build/lz4.o .build/lz4hc.o .build/lz4.d .build/lz4hc.d \
              .build/sh4zam/lz4.o .build/sh4zam/lz4hc.o \
              .build/sh4zam/lz4.d .build/sh4zam/lz4hc.d
-include $(LZ4_OBJS:.o=.d)

include $(KOS_BASE)/addons/Makefile.prefab
