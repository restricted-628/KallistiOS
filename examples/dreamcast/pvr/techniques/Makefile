# KallistiOS ##version##
# Dreamcast PVR technique gallery

TARGET = techniques.elf
OBJS = techniques.o
.PHONY: all clean run smoke
all: $(TARGET) order.elf

include $(KOS_BASE)/Makefile.rules

techniques.o: techniques.c instruments.h ../showcase_common.h

$(TARGET): $(OBJS) $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc -o $@ $(OBJS)

smoke: techniques-smoke.elf

techniques-smoke.elf: techniques.c instruments.h ../showcase_common.h $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc $(KOS_CFLAGS) -DTECHNIQUES_SMOKE -o $@ $<

run: $(TARGET)
	$(KOS_LOADER) $(TARGET)

clean:
	-rm -f $(TARGET) $(OBJS) order.elf techniques-smoke.elf

order.elf: order.c ../showcase_common.h $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc -o $@ $<
