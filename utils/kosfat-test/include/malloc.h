#ifndef KOSFAT_TEST_MALLOC_H
#define KOSFAT_TEST_MALLOC_H

#include <stdlib.h>
#include <sys/cdefs.h>

#ifndef __packed
#define __packed __attribute__((__packed__))
#endif

static inline void *memalign(size_t alignment, size_t size) {
    void *ptr;
    return posix_memalign(&ptr, alignment, size) == 0 ? ptr : NULL;
}

#endif
