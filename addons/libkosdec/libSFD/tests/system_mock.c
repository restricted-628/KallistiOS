#include "system_mock.h"
#include <dc/vblank.h>
#include <kos/irq.h>
#include <kos/timer.h>
#include <assert.h>
#include <errno.h>
#include <stddef.h>

bool sfd_test_in_irq;
uint64_t sfd_test_now;
unsigned sfd_test_tick_ms;
uint64_t timer_ms_gettime64(void) {
    assert(!sfd_test_in_irq);
    sfd_test_now += sfd_test_tick_ms;
    return sfd_test_now;
}
unsigned sfd_test_adds, sfd_test_removes;
int sfd_test_add_error, sfd_test_remove_error;
static int irq_mask;
static struct {
    void (*handler)(uint32_t, void *);
    void *context;
} slots[16];

int irq_inside_int(void) {
    return sfd_test_in_irq;
}

irq_mask_t irq_disable(void) {
    return irq_mask++;
}

void irq_restore(irq_mask_t old) {
    assert(old == irq_mask - 1);
    irq_mask = old;
}

int vblank_handler_add(void (*handler)(uint32_t, void *), void *context) {
    assert(!sfd_test_in_irq);
    if(sfd_test_add_error) {
        errno = sfd_test_add_error;
        return -1;
    }
    unsigned id = ++sfd_test_adds;
    assert(id < sizeof(slots) / sizeof(slots[0]));
    slots[id].handler = handler;
    slots[id].context = context;
    return (int)id;
}

int vblank_handler_remove(int id) {
    assert(!sfd_test_in_irq);
    if(sfd_test_remove_error) {
        errno = sfd_test_remove_error;
        return -1;
    }
    assert(id > 0 && (unsigned)id <= sfd_test_adds);
    if(!slots[id].handler) {
        errno = ENOENT;
        return -1;
    }
    ++sfd_test_removes;
    slots[id].handler = NULL;
    slots[id].context = NULL;
    return 0;
}

void sfd_test_field(void) {
    assert(!sfd_test_in_irq && !irq_mask);
    sfd_test_in_irq = true;
    for(unsigned id = 1; id <= sfd_test_adds; ++id)
        if(slots[id].handler)
            slots[id].handler(0, slots[id].context);
    sfd_test_in_irq = false;
}
