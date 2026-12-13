CC ?= cc
CFLAGS ?= -O2
include ../Makefile.host-test
CPPFLAGS += -Iinclude -I../pvr-reservation-test/include -I../../kernel/arch/dreamcast/include
TARGET = sh4der-glow-test
SOURCES = test.c ../../addons/libsh4der/kos/glow.c
all: $(TARGET)
$(TARGET): $(SOURCES) ../../addons/include/sh4der_kos_glow.h
	$(CC) $(CFLAGS) $(CPPFLAGS) $(SOURCES) -lm -o $@
PVR = ../../kernel/arch/dreamcast/hardware/pvr
HEAP = ../pvr-texture-heap-test
TRANSFER = $(HEAP)/heap-test.c ../../addons/libsh4der/kos/transfer.c \
    $(PVR)/pvr_mem_reservation.c $(PVR)/pvr_texture_reservation.c $(PVR)/pvr_texture_layout.c
transfer-test: $(TRANSFER) transfer-test.h $(HEAP)/readback-test.h $(HEAP)/include/dc/pvr.h \
               $(PVR)/pvr_texture_heap.c $(PVR)/pvr_readback.c ../../addons/include/sh4der_kos_transfer.h
	$(CC) $(CFLAGS) -DTEST_SH4DER_TRANSFER -I$(HEAP)/include -I../pvr-texture-layout-test/include \
	    -I$(PVR) $(CPPFLAGS) $(TRANSFER) -lm -o $@
test: $(TARGET) transfer-test
	./$(TARGET)
	./transfer-test
dreamcast:
	kos-cc native.c -lsh4der -o sh4der-glow-test.elf
clean:
	$(RM) $(TARGET) transfer-test sh4der-glow-test.elf
