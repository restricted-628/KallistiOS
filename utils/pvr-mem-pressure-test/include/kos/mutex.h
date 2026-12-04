typedef int mutex_t;
#define MUTEX_INITIALIZER 0
#define mutex_lock_irqsafe(m) ((void)(m),0)
#define mutex_unlock(m) ((void)(m),0)
