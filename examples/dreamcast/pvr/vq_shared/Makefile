# KallistiOS ##version##

TARGET = vq-shared.elf
OBJS = vq_shared.o

.PHONY: all clean
all: $(TARGET)

include $(KOS_BASE)/Makefile.rules

$(TARGET): $(OBJS) $(KOS_BASE)/lib/$(KOS_ARCH)/libkallisti.a
	kos-cc -o $@ $(OBJS)

clean:
	$(RM) $(TARGET) $(OBJS)
