/* KallistiOS ##version##

   newlib_getpid.c
   Copyright (C) 2004 Megan Potter
   Copyright (C) 2024 Falco Girgis

*/

#include <kos/thread.h>
#include <reent.h>

int _getpid_r(struct _reent *re) {
    (void)re;
    /* Before thd_init publishes the kernel thread it has no current pointer.
       Keep the startup PID equal to the first TID allocated by thd_init. */
    kthread_t *current = thd_get_current();
    return current ? thd_get_id(current) : 1;
}
