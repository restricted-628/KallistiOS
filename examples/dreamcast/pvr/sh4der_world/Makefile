TARGET = sh4der-world.elf
all: $(TARGET)
include $(KOS_BASE)/Makefile.rules
.PHONY: readback
readback: sh4der-readback.elf
sh4der-readback.elf: world.c $(KOS_BASE)/addons/lib/$(KOS_ARCH)/libsh4der.a $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc -DTEST_HOLLY_READBACK -o $@ world.c -lsh4der
$(TARGET): world.o $(KOS_BASE)/addons/lib/$(KOS_ARCH)/libsh4der.a
	kos-cc -o $@ world.o -lsh4der
world.o: $(KOS_BASE)/addons/include/sh4der_kos_world.h \
         $(KOS_BASE)/addons/include/sh4der_kos_geometry.h \
         $(KOS_BASE)/addons/include/sh4der/sh4der_guard.h
clean:
	$(RM) $(TARGET) world.o sh4der-readback.elf
