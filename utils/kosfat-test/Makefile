# Host regression for libkosfat table bounds and copy selection.
CC ?= cc
CFLAGS ?= -O2
include ../Makefile.host-test

FAT := ../../addons/libkosfat
TARGET := kosfat-test
SOURCES := kosfat-test.c $(FAT)/fat.c $(FAT)/bpb.c $(FAT)/fatfs.c

.PHONY: all test clean

all: test

$(TARGET): $(SOURCES) $(FAT)/fatfs.h $(FAT)/bpb.h $(FAT)/fatinternal.h include/malloc.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DFAT_NOT_IN_KOS -include include/malloc.h -Iinclude -I$(FAT) -o $@ $(SOURCES)

test: $(TARGET)
	./$(TARGET)

clean:
	$(RM) $(TARGET)
	$(RM) -r $(TARGET).dSYM
