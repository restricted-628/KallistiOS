# KallistiOS ##version##
# Caller-owned SH4DER-PVR computations; no upstream PVR lifecycle code.
TARGET = libsh4der.a
.DEFAULT_GOAL := defaultall

OBJS = .build/sh4der_core.o .build/sh4der_blade.o \
       .build/sh4der_holo.o .build/sh4der_bloom.o \
       .build/sh4dow_dc.o .build/sh4dow_foot.o .build/compact.o .build/geometry.o .build/screen.o .build/frame.o .build/glow.o .build/image.o .build/focus.o .build/warp.o .build/ca.o .build/shafts.o .build/overlay.o .build/lens.o .build/visor.o .build/torch.o .build/torch_cpu.o .build/trail.o .build/look.o .build/ao.o

ifeq ($(wildcard upstream/include/sh4der_core.h),)
ifneq ($(MAKECMDGOALS),clean)
$(error SH4DER-PVR is missing. Initialize addons/libsh4der/upstream from the KOS root (see README.md))
endif
endif

KOS_CFLAGS += -Iupstream/include
KOS_CFLAGS += -DSHZ_TLS_MODEL=SHZ_TLS_IMPLICIT

OBJS += .build/scene.o .build/world.o .build/water_strip.o .build/routed_lighting.o .build/spotlight.o .build/chunk.o
OBJS += .build/transfer.o
$(OBJS): Makefile $(wildcard upstream/include/*.h)

.build/transfer.o: kos/transfer.c ../include/sh4der_kos_transfer.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/chunk.o: kos/chunk.c ../include/sh4der_kos_chunk.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/scene.o: kos/scene.c ../include/sh4der_kos_scene.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/spotlight.o: kos/spotlight.c ../include/sh4der_kos_spotlight.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/routed_lighting.o: kos/routed_lighting.c ../include/sh4der_kos_routed_lighting.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/world.o: kos/world.c ../include/sh4der_kos_world.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/water_strip.o: kos/water_strip.c ../include/sh4der_kos_geometry.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/compact.o: kos/compact.c ../include/sh4der_kos.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/geometry.o: kos/geometry.c ../include/sh4der_kos_geometry.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/screen.o: kos/screen.c ../include/sh4der_kos_screen.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/frame.o: kos/frame.c ../include/sh4der_kos_frame.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/glow.o: kos/glow.c ../include/sh4der_kos_glow.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/image.o: kos/image.c ../include/sh4der_kos_image.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/focus.o: kos/focus.c ../include/sh4der_kos_focus.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/warp.o: kos/warp.c ../include/sh4der_kos_warp.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/ca.o: kos/ca.c ../include/sh4der_kos_ca.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/shafts.o: kos/shafts.c ../include/sh4der_kos_shafts.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/overlay.o: kos/overlay.c ../include/sh4der_kos_overlay.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/lens.o: kos/lens.c ../include/sh4der_kos_lens.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/visor.o: kos/visor.c ../include/sh4der_kos_visor.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/torch.o: kos/torch.c ../include/sh4der_kos_torch.h upstream/src/sh4der_torch.c
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/torch_cpu.o: kos/torch_cpu.c ../include/sh4der_kos_torch.h upstream/src/sh4der_torch.c
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/trail.o: kos/trail.c ../include/sh4der_kos_trail.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/look.o: kos/look.c ../include/sh4der_kos_look.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/ao.o: kos/ao.c ../include/sh4der_kos_ao.h
	@mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

.build/%.o: upstream/src/%.c
	mkdir -p $(@D)
	kos-cc $(CFLAGS) $(CPPFLAGS) -MD -MP -c $< -o $@

LOCAL_CLEAN = $(OBJS:.o=.d)
-include $(OBJS:.o=.d)
include $(KOS_BASE)/addons/Makefile.prefab
