/* KallistiOS ##version##

   addons/liblz4/lz4_block_service.c
   Copyright (C) 2026 Joseph Black
*/

#include <kos/lz4_block_service.h>
#include <arch/irq.h>
#include <lz4.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

enum job_state { UNUSED, QUEUED, RUNNING, CANCEL, DONE };

struct lz4_block_service {
    fiber_service_t *fiber;
    lz4_block_job_t *head, *tail;
    size_t capacity, count, max_bytes;
    lz4_block_direction_t direction;
    void *workspace;
    size_t scratch_bytes;
    bool entered, stopped;
};

static int fail(int error) {
    errno = error;
    return -1;
}

/* Never run the codec or the consumer inside the queue critical section. */
static int process(lz4_block_service_t *s, lz4_block_job_t *job) {
    int input = (int)job->source_bytes;
    int output = (int)job->destination_bytes;

    if(s->direction == LZ4_BLOCK_ENCODE) {
        int n = LZ4_compress_fast_extState(s->workspace, job->source,
                                          job->destination, input, output, 1);
        if(!n)
            return ENOSPC;

        job->produced = (size_t)n;
    }
    else {
        void *dest = job->destination ? job->destination : s->workspace;
        if(LZ4_decompress_safe(job->source, dest, input, output) != output)
            return EILSEQ;

        if(job->consume) {
            int rc = job->consume(dest, job->destination_bytes,
                                  job->destination ? s->workspace : NULL,
                                  job->destination ? s->scratch_bytes : 0,
                                  job->data);
            if(rc)
                return rc > 0 ? rc : EIO;
        }
        job->produced = job->destination_bytes;
    }

    return 0;
}

/* The head remains linked until the consumer returns. Once DONE is visible
   the owner can immediately reuse or free the request. */
static void finish(lz4_block_service_t *s, int error) {
    irq_mask_t irq = irq_disable();
    lz4_block_job_t *job = s->head;

    s->head = job->next;
    if(!s->head)
        s->tail = NULL;
    --s->count;
    job->next = NULL;
    job->error = error;
    job->state = DONE;
    irq_restore(irq);
}

static void stop(lz4_block_service_t *s) {
    irq_mask_t irq = irq_disable();
    s->stopped = true;
    irq_restore(irq);

    while(s->head)
        finish(s, ECANCELED);
}

static void worker(fiber_service_t *self, void *data) {
    lz4_block_service_t *s = data;
    irq_mask_t irq = irq_disable();
    s->entered = true;
    irq_restore(irq);

    while(!fiber_service_stop_requested(self)) {
        irq = irq_disable();
        lz4_block_job_t *job = s->head;
        bool cancel = job && job->state == CANCEL;
        if(job)
            job->state = RUNNING;
        irq_restore(irq);

        if(!job) {
            if(fiber_service_wait(self, 0) < 0)
                break;
            continue;
        }

        finish(s, cancel ? ECANCELED : process(s, job));
        if(fiber_service_yield(self) < 0)
            break;
    }

    stop(s);
}

lz4_block_service_t *lz4_block_service_add(fiber_service_executor_t *executor,
    void *stack, size_t stack_bytes, lz4_block_direction_t direction,
    size_t capacity, size_t max_bytes, size_t scratch_bytes) {
    lz4_block_service_t *s;
    size_t workspace;

    if(!executor || !stack || !stack_bytes || !capacity || !max_bytes ||
       max_bytes > LZ4_MAX_INPUT_SIZE ||
       (direction != LZ4_BLOCK_ENCODE && direction != LZ4_BLOCK_DECODE) ||
       (direction == LZ4_BLOCK_ENCODE && scratch_bytes)) {
        errno = EINVAL;
        return NULL;
    }
    if(irq_inside_int()) {
        errno = EPERM;
        return NULL;
    }

    s = calloc(1, sizeof(*s));
    if(!s) {
        errno = ENOMEM;
        return NULL;
    }
    s->capacity = capacity;
    s->max_bytes = max_bytes;
    s->direction = direction;
    s->scratch_bytes = scratch_bytes;
    workspace = direction == LZ4_BLOCK_ENCODE ?
                (size_t)LZ4_sizeofState() : scratch_bytes;
    if(workspace) {
        s->workspace = malloc(workspace);
        if(!s->workspace) {
            free(s);
            errno = ENOMEM;
            return NULL;
        }
    }

    s->fiber = fiber_service_add(executor, stack, stack_bytes, worker, s);
    if(!s->fiber) {
        int error = errno;
        free(s->workspace);
        free(s);
        errno = error;
        return NULL;
    }
    return s;
}

int lz4_block_submit(lz4_block_service_t *s, lz4_block_job_t *job) {
    if(!s || !job || !job->source || !job->source_bytes ||
       !job->destination_bytes)
        return fail(EINVAL);

    if(s->direction == LZ4_BLOCK_ENCODE) {
        if(!job->destination || job->consume)
            return fail(EINVAL);
        if(job->source_bytes > s->max_bytes || job->destination_bytes > INT_MAX)
            return fail(EFBIG);
    }
    else {
        if(!job->destination && !job->consume)
            return fail(EINVAL);
        if(job->destination_bytes > s->max_bytes ||
           job->source_bytes > (size_t)LZ4_compressBound((int)s->max_bytes) ||
           (!job->destination && job->destination_bytes > s->scratch_bytes))
            return fail(EFBIG);
    }

    irq_mask_t irq = irq_disable();
    int error = 0;
    if(s->stopped)
        error = ECANCELED;
    else if(job->state != UNUSED && job->state != DONE)
        error = EBUSY;
    else if(s->count == s->capacity)
        error = EAGAIN;
    /* Wake only signals the carrier. Keep admission and publication atomic
       so a refused wake cannot leave a borrowed request in the FIFO. */
    else if(fiber_service_wake(s->fiber) < 0)
        error = errno;
    else {
        job->state = QUEUED;
        job->next = NULL;
        if(s->tail)
            s->tail->next = job;
        else
            s->head = job;
        s->tail = job;
        ++s->count;
    }
    irq_restore(irq);
    return error ? fail(error) : 0;
}

int lz4_block_cancel(lz4_block_job_t *job) {
    if(!job)
        return fail(EINVAL);

    irq_mask_t irq = irq_disable();
    int state = job->state;
    if(state == QUEUED)
        job->state = CANCEL;
    irq_restore(irq);
    if(state == RUNNING)
        return fail(EBUSY);
    return state == QUEUED || state == CANCEL ? 0 : fail(EINVAL);
}

int lz4_block_poll(const lz4_block_job_t *job, size_t *bytes) {
    if(!job)
        return fail(EINVAL);

    irq_mask_t irq = irq_disable();
    int state = job->state;
    int error = 0;
    if(state == DONE) {
        error = job->error;
        if(!error && bytes)
            *bytes = job->produced;
    }
    irq_restore(irq);
    if(state == UNUSED)
        return fail(EINVAL);
    return error ? fail(error) : state == DONE;
}

int lz4_block_service_destroy(lz4_block_service_t *s) {
    if(!s)
        return fail(EINVAL);
    if(irq_inside_int())
        return fail(EPERM);

    irq_mask_t irq = irq_disable();
    bool busy = s->entered && !s->stopped;
    irq_restore(irq);
    if(busy)
        return fail(EBUSY);

    /* Executor shutdown can skip a service that never entered its fiber. */
    stop(s);
    free(s->workspace);
    free(s);
    return 0;
}
