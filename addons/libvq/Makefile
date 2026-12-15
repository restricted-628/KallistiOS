CC ?= cc
AR ?= ar
CFLAGS ?= -O3
PVR_DIR = ../../utils/pvrtex
PRIVATE_FLAGS = -I. -I$(PVR_DIR) -I$(PVR_DIR)/libavutil -DCONFIG_MEMORY_POISONING=0 -DHAVE_FAST_UNALIGNED=0
PVR_OBJS = pvr_texture.o vqcompress.o tddither.o mycommon.o stb_image_resize_impl.o \
	elbg.o mem.o log.o bprint.o avstring.o lfg.o crc.o md5.o
OBJS = vq.o vq_encode.o vq_vector.o vq_legacy_train.o vq_vqf.o vq_shared.o mip_filter.o pvr_texture_encoder.o $(PVR_OBJS)
.PHONY: all test clean
all: libvq.a
libvq.a: $(OBJS)
	$(AR) rcs $@ $^
vq.o: vq.c vq.h vq_metric.h vq_encode.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -c $< -o $@
pvr_texture_encoder.o: pvr_texture_encoder.c pvr_texture_encoder.h
	$(CC) $(CPPFLAGS) $(PRIVATE_FLAGS) $(CFLAGS) -std=gnu17 -MMD -MP -c $< -o $@
vq_encode.o: vq_encode.c vq_encode.h pvr_texture_encoder.h
	$(CC) $(CPPFLAGS) $(PRIVATE_FLAGS) $(CFLAGS) -std=gnu17 -MMD -MP -c $< -o $@
vq_vqf.o: vq_vqf.c vq_encode.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -c $< -o $@
vq_vector.o: vq_vector.c vq_encode.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -c $< -o $@
vq_legacy_train.o: vq_legacy_train.c vq_encode.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -c $< -o $@
vq_shared.o: vq_shared.c vq_shared.h vq_encode.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -c $< -o $@
mip_filter.o: mip_filter.c mip_filter.h pvr_texture_encoder.h
	$(CC) $(CPPFLAGS) $(PRIVATE_FLAGS) $(CFLAGS) -std=gnu17 -MMD -MP -c $< -o $@
$(PVR_OBJS): %.o: $(PVR_DIR)/%.c
	$(CC) $(CPPFLAGS) $(PRIVATE_FLAGS) $(CFLAGS) -std=gnu17 -MMD -MP -c $< -o $@
-include $(OBJS:.o=.d)
test: test-vq test-encode test-shared test-shared-dc
	./test-vq
	./test-encode
	./test-shared
	./test-shared-dc
test-vq: test.c vq.c vq.h vq_metric.h vq_encode.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 test.c vq.c -lm -o $@
test-encode: test_encode.c vq_encode.h vq_metric.h libvq.a
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 test_encode.c libvq.a -lm -o $@
test-shared: test_shared.c vq_shared.h vq_encode.h libvq.a
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 test_shared.c libvq.a -lm -o $@
test-shared-dc: test_shared_dc.c vq_shared_dc.c vq_shared_dc.h tests/shared-dc/dc/pvr.h vq_shared.c vq_shared.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Itests/shared-dc -std=c11 test_shared_dc.c vq_shared_dc.c vq_shared.c -o $@
clean:
	$(RM) $(OBJS) $(OBJS:.o=.d) libvq.a test-vq test-encode test-shared test-shared-dc
