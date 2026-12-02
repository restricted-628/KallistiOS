CC ?= cc
AR ?= ar
CFLAGS ?= -O2
.PHONY: all test clean
all: libvq.a
libvq.a: vq.o
	$(AR) rcs $@ $^
vq.o: vq.c vq.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -c $< -o $@
test: test-vq
	./test-vq
test-vq: test.c vq.c vq.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 test.c vq.c -lm -o $@
clean:
	$(RM) vq.o libvq.a test-vq
