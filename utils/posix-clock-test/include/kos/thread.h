#ifndef TEST_KOS_THREAD_H
#define TEST_KOS_THREAD_H
#include <stdint.h>
#include <sys/types.h>
typedef struct kthread { int token; } kthread_t;
int thd_get_id(const kthread_t *thread);
kthread_t *thd_get_current(void);
uint64_t thd_get_cpu_time(kthread_t *thread);
uint64_t thd_get_total_cpu_time(void);
#endif
