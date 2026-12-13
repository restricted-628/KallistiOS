TARGET = sh4der-scene.elf
HOST_CC ?= cc
all: $(TARGET)
include $(KOS_BASE)/Makefile.rules
.PHONY: transfers
transfers: sh4der-transfers.elf
sh4der-transfers.elf: scene.c atlas.inc $(KOS_BASE)/addons/lib/$(KOS_ARCH)/libsh4der.a $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc -DTEST_SH4DER_TRANSFERS -o $@ scene.c -lsh4der
$(TARGET): scene.o $(KOS_BASE)/addons/lib/$(KOS_ARCH)/libsh4der.a $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc -o $@ scene.o -lsh4der
scene.o: scene.c atlas.inc $(KOS_BASE)/addons/include/sh4der_kos_scene.h
cook-atlas: cook-atlas.c
	$(HOST_CC) -std=gnu17 -O2 -isystem $(KOS_BASE)/addons/include -DSHZ_TLS_MODEL=SHZ_TLS_PTHREAD -MD -MF cook-atlas.d $< -lm -o $@
atlas.inc: cook-atlas
	./cook-atlas > $@.tmp && mv $@.tmp $@
-include cook-atlas.d
clean:
	$(RM) $(TARGET) sh4der-transfers.elf scene.o cook-atlas cook-atlas.d atlas.inc atlas.inc.tmp
