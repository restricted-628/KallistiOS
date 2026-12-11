/* KallistiOS ##version##
   POSIX clock argument/return-value regression probe.
   Copyright (C) 2026 Joseph Black
*/
#include <kos.h>
#include <sys/resource.h>
#include "../../../../../utils/posix-clock-test/contract.h"

KOS_INIT_FLAGS(INIT_DEFAULT & ~INIT_CDROM);

/* Keep a named thread alive until its caller finishes changing priority. */
static semaphore_t gate;
static pid_t child_pid;
static int child_nice;
static void *child(void *arg) {
    (void)arg;
    if(sem_wait(&gate) == 0) {
        child_pid = getpid();
        child_nice = getpriority(PRIO_PROCESS, 0);
    }
    return NULL;
}

static void check_named_thread(void) {
    CHECK(sem_init(&gate, 0) == 0);
    kthread_t *thd = thd_create(false, child, NULL);
    CHECK(thd != NULL);
    tid_t id = thd_get_id(thd);
    CHECK(getpid() != id);
    CHECK(setpriority(PRIO_PROCESS, id, 4) == 0);
    CHECK(getpriority(PRIO_PROCESS, id) == 4);
    CHECK(sem_signal(&gate) == 0);
    CHECK(thd_join(thd, NULL) == 0);
    CHECK(child_pid == id && child_nice == 4);
    CHECK(getpriority(PRIO_PROCESS, id) == -1 && errno == ESRCH);
    CHECK(sem_destroy(&gate) == 0);
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    check_pid();
    check_named_thread();
    check_res();
    check_set();
    const clockid_t ids[] = {CLOCK_REALTIME, CLOCK_MONOTONIC,
        CLOCK_PROCESS_CPUTIME_ID, CLOCK_THREAD_CPUTIME_ID};
    for(unsigned i = 0; i < 4; ++i) {
        struct timespec ts;
        CHECK(clock_gettime(ids[i], &ts) == 0);
        CHECK(ts.tv_nsec >= 0 && ts.tv_nsec < 1000000000L);
    }
    printf("POSIX-CLOCK: PASS checks=%u rtc-write=0\n", checks);
    return 0;
}
