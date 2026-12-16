# KallistiOS ##version##
# Copyright (C) 2026 Joseph Black

TARGET = lz4-block-service.elf
OBJS = lz4-block-service.o

all: $(TARGET)

include $(KOS_BASE)/Makefile.rules

$(TARGET): $(OBJS) $(KOS_BASE)/addons/lib/dreamcast/liblz4.a
	kos-cc -o $@ $(OBJS) -llz4

clean:
	-rm -f $(OBJS) $(TARGET)

run: $(TARGET)
	$(KOS_LOADER) $(TARGET)
