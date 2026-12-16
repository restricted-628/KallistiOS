CC ?= cc
CFLAGS ?= -O2
include ../Makefile.host-test
CPPFLAGS += -I../pvr-chunk-render-test/include -I../../kernel/arch/dreamcast/include
CPPFLAGS += -I../../addons/libsh4der/upstream/include
TARGET = sh4der-compact-test
SOURCES = ../../addons/libsh4der/kos/geometry.c ../../addons/libsh4der/upstream/src/sh4dow_foot.c ../../addons/libsh4der/upstream/src/sh4dow_dc.c test.c ../../addons/libsh4der/kos/compact.c \
          ../../kernel/arch/dreamcast/hardware/pvr/pvr_chunk_model.c \
          ../../kernel/arch/dreamcast/hardware/pvr/pvr_chunk_route.c \
          ../../kernel/arch/dreamcast/hardware/pvr/pvr_chunk_render.c \
          ../../kernel/arch/dreamcast/hardware/pvr/pvr_frustum.c \
          ../../kernel/arch/dreamcast/hardware/pvr/pvr_geometry.c \
          ../../addons/libsh4der/upstream/src/sh4der_core.c \
          ../../addons/libsh4der/upstream/src/sh4der_blade.c \
          ../../addons/libsh4der/upstream/src/sh4der_bloom.c \
          ../../addons/libsh4der/upstream/src/sh4der_holo.c \
          ../../addons/libsh4der/kos/water_strip.c
all: $(TARGET)
$(TARGET): ../../addons/include/sh4der_kos_uvwarp.h ../../addons/include/sh4der/sh4der_uvwarp.h
$(TARGET): ../../addons/include/sh4der/sh4der_guard.h
$(TARGET): $(SOURCES) ../../addons/include/sh4der_kos.h ../../addons/include/sh4der_kos_geometry.h ../../examples/dreamcast/pvr/sh4der_compact/effects.h
	$(CC) $(CFLAGS) $(CPPFLAGS) $(SOURCES) $(LDLIBS) -o $@
CHUNK_SOURCES = chunk-test.c ../../addons/libsh4der/kos/chunk.c \
    $(addprefix ../../kernel/arch/dreamcast/hardware/pvr/,pvr_chunk_model.c pvr_chunk_render.c pvr_chunk_cache.c pvr_geometry.c pvr_frustum.c)
chunk-test: $(CHUNK_SOURCES) ../../addons/include/sh4der_kos_chunk.h \
            ../../addons/include/ksma_strips.h ../../addons/include/ksma_twiddle.h \
            ../../addons/include/ksma_planes.h ../../addons/include/sh4der/sh4der_tri_split.h \
            sh4zam-state.o sh4zam-matrix.o
	$(CC) $(CFLAGS) -I../pvr-chunk-render-test/include -I../pvr-chunk-texture-asset-test/include \
	    $(CPPFLAGS) $(CHUNK_SOURCES) $(LDLIBS) -o $@
test: $(TARGET) routed-test spotlight-test chunk-test
	./chunk-test
	./$(TARGET)
	./$(TARGET) --cook-foot > cooked-foot.actual.h
	cmp cooked-foot.h cooked-foot.actual.h
.PHONY: routed-test
routed-test: routed-lighting-test
	./routed-lighting-test

ROUTED_SOURCES = routed-lighting-test.c ../../addons/libsh4der/kos/routed_lighting.c
routed-lighting-test: $(ROUTED_SOURCES) ../../addons/include/sh4der_kos_routed_lighting.h
	$(CC) $(CFLAGS) $(CPPFLAGS) $(ROUTED_SOURCES) -lm -o $@

.PHONY: spotlight-test
spotlight-test: spotlight-oracle
	./spotlight-oracle

SPOT_SOURCES = spotlight-test.c ../../addons/libsh4der/kos/spotlight.c
spotlight-oracle: $(SPOT_SOURCES) ../../addons/include/sh4der_kos_spotlight.h
	$(CC) $(CFLAGS) $(CPPFLAGS) $(SPOT_SOURCES) -lm -o $@

dreamcast:
	kos-cc chunk-test.c -lsh4der -lm -o sh4der-chunk-test.elf
	kos-cc spotlight-test.c -lsh4der -lm -o spotlight-oracle.elf
	kos-cc routed-lighting-test.c -lsh4der -lm -o routed-lighting-test.elf
	kos-cc native.c -lsh4der -o sh4der-compact-test.elf
	kos-cc foot-native.c -lsh4der -o sh4der-foot-test.elf
clean:
	$(RM) chunk-test sh4der-chunk-test.elf
	$(RM) $(TARGET) spotlight-oracle spotlight-oracle.elf routed-lighting-test routed-lighting-test.elf cooked-foot.actual.h sh4der-compact-test.elf sh4der-foot-test.elf
include ../Makefile.sh4zam-state

.PHONY: scene-test clean-scene
test: scene-test
scene-test: scene-oracle
	./scene-oracle
scene-oracle: scene-test.c ../../addons/libsh4der/kos/scene.c ../../addons/include/sh4der_kos_scene.h sh4zam-state.o sh4zam-matrix.o
	$(CC) $(CFLAGS) $(CPPFLAGS) $(filter %.c,$^) $(LDLIBS) -o $@
clean: clean-scene
clean-scene:
	$(RM) scene-oracle
