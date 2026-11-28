# KallistiOS ##version##
#
# KOS build adapter for the pinned upstream LZ4 library
# Copyright (C) 2011-2020 Yann Collet
# Copyright (C) 2026 Joseph Black
#

TARGET = liblz4.a
.DEFAULT_GOAL := defaultall

LZ4_LIB = upstream/lib
LZ4_OBJS = .build/lz4.o .build/lz4frame.o .build/lz4hc.o .build/xxhash.o
OBJS = $(LZ4_OBJS) pvr_chunk_asset_lz4.o pvr_chunk_asset_lz4_service.o

ifeq ($(wildcard $(LZ4_LIB)/lz4.h),)
ifneq ($(MAKECMDGOALS),clean)
$(error LZ4 is missing. Run git submodule update --init addons/liblz4/upstream from the KOS root)
endif
endif

# Keep large one-shot compression contexts off the SH-4 stack. Applications
# still pay no heap cost until they create or use a frame compression context.
KOS_CFLAGS += $(KOS_CSTD) -Wextra -DLZ4F_HEAPMODE=1

# Write build outputs to the addon directory, outside the upstream checkout.
.build/%.o: $(LZ4_LIB)/%.c
	mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MMD -MP -c $< -o $@

pvr_chunk_asset_lz4.o: $(LZ4_LIB)/lz4frame.h $(LZ4_LIB)/lz4.h

LOCAL_CLEAN = $(LZ4_OBJS:.o=.d)
-include $(LZ4_OBJS:.o=.d)

include $(KOS_BASE)/addons/Makefile.prefab
