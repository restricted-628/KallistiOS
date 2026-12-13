#ifndef SFD_TEST_SYSTEM_MOCK_H
#define SFD_TEST_SYSTEM_MOCK_H
#include <stdbool.h>
#include <stdint.h>
extern uint64_t sfd_test_now;
extern unsigned sfd_test_tick_ms;
extern bool sfd_test_in_irq;
extern unsigned sfd_test_adds, sfd_test_removes;
extern int sfd_test_add_error, sfd_test_remove_error;
void sfd_test_field(void);
#endif
