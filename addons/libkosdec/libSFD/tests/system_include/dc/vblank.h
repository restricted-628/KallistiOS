#ifndef SFD_TEST_VBLANK_H
#define SFD_TEST_VBLANK_H
#include <stdint.h>
int vblank_handler_add(void (*handler)(uint32_t, void *), void *context);
int vblank_handler_remove(int handle);
#endif
