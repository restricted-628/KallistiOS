/* KallistiOS ##version##

   kos/lz4_block_service.h
   Copyright (C) 2026 Joseph Black
*/

/** \file kos/lz4_block_service.h
    \brief Persistent encoder and decoder services for independent raw LZ4 blocks.

    Link liblz4. Add one service per desired direction to the same unstarted
    executor. Each turn handles one complete block, not a time slice. Bound
    block sizes and any postprocessing to suit the other services.
*/

#ifndef __KOS_LZ4_BLOCK_SERVICE_H
#define __KOS_LZ4_BLOCK_SERVICE_H

#include <kos/cdefs.h>
#include <kos/fiber_service.h>
#include <stddef.h>

__BEGIN_DECLS

typedef struct lz4_block_service lz4_block_service_t;

typedef enum {
    LZ4_BLOCK_ENCODE,
    LZ4_BLOCK_DECODE
} lz4_block_direction_t;

/** \brief Optional synchronous consumer, called only on exact successful decode.

    Return zero or a positive errno. Do not block, yield, retain scratch, or
    publish unfinished output. For a NULL destination, output itself occupies
    the service scratch and the extra scratch arguments are NULL and zero.
*/
typedef int (*lz4_block_consumer_t)(void *output, size_t bytes,
                                    void *scratch, size_t scratch_bytes,
                                    void *data);

/** \brief Caller-owned request. Zero-initialize before first use.

    source_bytes is the exact input length. destination_bytes is the encoder's
    capacity or the decoder's exact expected length. Use nonempty blocks.
    Buffers must be disjoint except for documented LZ4 in-place decompression
    (compressed input at the end of a sufficiently oversized allocation).
    For scratch-only decoding, omit destination and supply a consumer.
    Keep the request, buffers and callback data exclusively borrowed until
    poll reports retirement. Reuse only after that, with one owner per job.
*/
typedef struct lz4_block_job {
    const void *source;
    size_t source_bytes;
    void *destination;
    size_t destination_bytes;
    lz4_block_consumer_t consume;
    void *data;

    /* Private queue and completion fields. */
    struct lz4_block_job *next;
    size_t produced;
    int state;
    int error;
} lz4_block_job_t;

/** \brief Register a persistent worker. Returns NULL and sets errno on failure.

    The stack is borrowed through executor destruction. capacity counts
    outstanding jobs, including the active one. max_bytes bounds uncompressed
    bytes per turn. Compression reserves LZ4_sizeofState() once; pass zero
    scratch_bytes. Decode reserves scratch_bytes once (zero for direct decode).
    No per-request allocation. No dictionaries or LZ4 Frame parsing.
*/
lz4_block_service_t *lz4_block_service_add(fiber_service_executor_t *executor,
    void *stack, size_t stack_bytes, lz4_block_direction_t direction,
    size_t capacity, size_t max_bytes, size_t scratch_bytes);

/** \brief Queue a job, returning 0 or -1 with errno.
    EAGAIN means full, EBUSY means already borrowed, EFBIG exceeds a limit.
    Stop all producers before destroying the executor.
*/
int lz4_block_submit(lz4_block_service_t *service, lz4_block_job_t *job);

/** \brief Request queued cancellation. EBUSY means execution already began.
    Returns 0 on acceptance or -1 with errno. Always poll for retirement.
*/
int lz4_block_cancel(lz4_block_job_t *job);

/** \brief Return 0 pending, 1 successful, or -1 with errno.
    Success optionally returns the output length. A submitted job retires
    on either nonzero result. Errors include ECANCELED, ENOSPC on encode,
    EILSEQ on malformed or wrong-length decode, and consumer errors.
    Discard failed output. An unsubmitted job reports EINVAL.
*/
int lz4_block_poll(const lz4_block_job_t *job, size_t *bytes);

/** \brief Release the worker only AFTER successful executor destruction.
    Running work may finish. Pending jobs are cancelled, including when the
    executor never ran. Poll before reusing their storage. Never call from
    a service or interrupt. Returns 0 or -1 with errno.
*/
int lz4_block_service_destroy(lz4_block_service_t *service);

__END_DECLS
#endif
