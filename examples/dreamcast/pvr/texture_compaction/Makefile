# KallistiOS ##version##
#
# Managed texture compaction image check
# Copyright (C) 2026 Joseph Black
#

TARGET = texture_compaction.elf
OBJS = texture_compaction.o

.PHONY: all clean run dist

all: $(TARGET)

include $(KOS_BASE)/Makefile.rules

.PHONY: readback
readback: heap-readback.elf
heap-readback.elf: texture_compaction.c $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc -DTEST_HOLLY_READBACK -o $@ texture_compaction.c

clean:
	-rm -f $(TARGET) $(OBJS) heap-readback.elf

$(TARGET): $(OBJS) $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc -o $(TARGET) $(OBJS)

run: $(TARGET)
	$(KOS_LOADER) $(TARGET)

dist: $(TARGET)
	-rm -f $(OBJS)
	$(KOS_STRIP) $(TARGET)
