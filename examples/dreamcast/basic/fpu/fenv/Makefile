# KallistiOS ##version##
#
# examples/dreamcast/basic/fpu/fenv/Makefile
# Copyright (C) 2026 Joseph Black
#

TARGET = fenv.elf
OBJS = fenv.o
KOS_CFLAGS += -frounding-math -fno-fast-math

all: $(TARGET)

include $(KOS_BASE)/Makefile.rules

$(TARGET): $(OBJS)
	kos-cc -o $@ $(OBJS)

clean:
	-rm -f $(OBJS) $(TARGET)

run: $(TARGET)
	$(KOS_LOADER) $(TARGET)
