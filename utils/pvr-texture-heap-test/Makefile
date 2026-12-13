CC ?= cc
CFLAGS ?= -O2
include ../Makefile.host-test
PVR = ../../kernel/arch/dreamcast/hardware/pvr
INC = -Iinclude -I../pvr-texture-layout-test/include -I../../kernel/arch/dreamcast/include -I$(PVR)
SRCS = heap-test.c $(PVR)/pvr_mem_reservation.c $(PVR)/pvr_texture_reservation.c $(PVR)/pvr_texture_layout.c
.PHONY: test clean
test: heap-test
	./heap-test
heap-test: readback-test.h $(PVR)/pvr_readback.c ../../kernel/arch/dreamcast/include/dc/pvr/pvr_readback.h
heap-test: $(SRCS) $(PVR)/pvr_texture_heap.c ../../kernel/arch/dreamcast/include/dc/pvr/pvr_texture_heap.h
	$(CC) $(CFLAGS) $(INC) $(SRCS) -o $@
clean:
	$(RM) heap-test
