CC ?= cc
CFLAGS ?= -O2
include ../Makefile.host-test
include ../Makefile.host-lz4
CFLAGS += $(HOST_LZ4_WARNINGS)
CPPFLAGS += -Iinclude -I../pvr-chunk-model-test/include \
            -I../../kernel/arch/dreamcast/include -I../../addons/include \
            -include test-alloc.h -DLZ4F_HEAPMODE=1
TARGET = lz4-adapter-test
SOURCES = test.c test-alloc.c \
          ../../addons/liblz4/lz4_block_service.c \
          ../../addons/liblz4/pvr_chunk_asset_lz4.c \
          $(LZ4_HOST_SOURCES)
HEADERS = test-alloc.h frame-cases.h block-cases.h $(wildcard include/*/*.h) \
          ../../addons/include/kos/lz4_block_service.h \
          ../../addons/include/kos/pvr_chunk_asset_lz4.h \
          ../../addons/include/kos/pvr_chunk_asset_lz4_service.h \
          ../../addons/liblz4/pvr_chunk_asset_lz4_service.c

.PHONY: all test clean
all: $(TARGET)
$(TARGET): $(SOURCES) $(LZ4_HOST_HEADERS) $(HEADERS)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(SOURCES) -o $@
test: $(TARGET)
	./$(TARGET)
clean:
	rm -f $(TARGET)
