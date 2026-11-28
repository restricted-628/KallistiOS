#ifndef SFD_TEST_IRQ_H
#define SFD_TEST_IRQ_H
typedef int irq_mask_t;
int irq_inside_int(void);
irq_mask_t irq_disable(void);
void irq_restore(irq_mask_t old);
#endif
