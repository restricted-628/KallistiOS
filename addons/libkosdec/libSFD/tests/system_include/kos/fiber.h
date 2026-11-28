#ifndef SFD_TEST_FIBER_H
#define SFD_TEST_FIBER_H
#include <stddef.h>
#define KOS_FIBER_STACK_MIN 1024u
typedef struct kfiber kfiber_t;
typedef void (*kfiber_entry_t)(void *);
kfiber_t *fiber_attach(void);
kfiber_t *fiber_current(void);
kfiber_t *fiber_main(void);
kfiber_t *fiber_create(void *, size_t, kfiber_entry_t, void *);
int fiber_switch(kfiber_t *);
int fiber_destroy(kfiber_t *);
#endif
