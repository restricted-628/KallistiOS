CC ?= cc
CFLAGS ?= -O2
include ../Makefile.host-test
CORE = ../../kernel/arch/dreamcast/hardware/pvr
.PHONY: check test clean
test: check
check: pressure-test
	./pressure-test
pressure-test: pressure-test.c $(CORE)/pvr_mem_core.c $(CORE)/pvr_mem_core.h
	$(CC) $(CFLAGS) -Iinclude -isystem $(CORE) $< -o $@
clean:
	$(RM) pressure-test
