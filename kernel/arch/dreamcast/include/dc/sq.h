/* KallistiOS ##version##

   kernel/arch/dreamcast/include/dc/sq.h
   Copyright (C) 2000-2001 Andrew Kieschnick
   Copyright (C) 2023 Falco Girgis
   Copyright (C) 2023 Ruslan Rostovtsev
   Copyright (C) 2023-2024 Andy Barajas
   Copyright (C) 2026 Joseph Black
*/

/** \file    dc/sq.h
    \ingroup store_queues
    \brief   Functions to access the SH4 Store Queues.

    \author Andrew Kieschnick
    \author Falco Girgis
    \author Andy Barajas
    \author Ruslan Rostovtsev
*/

/** \defgroup  store_queues Store Queues
    \brief     SH4 CPU Peripheral for burst memory transactions.
    \ingroup   system

    The store queues are a way to do efficient burst transfers from the CPU to
    external memory. They can be used in a variety of ways, such as to transfer
    a texture to PVR memory. The transfers are in units of 32-bytes, and the
    destinations must be 32-byte aligned.

    \note
    Mastery over knowing when and how to utilize the store queues is
    important when trying to push the limits of the Dreamcast, specifically
    when transferring chunks of data between regions of memory. It is often
    the case that the DMA is faster for transactions which are consistently
    large; however, the store queues tend to have better performance and
    have less configuration overhead when bursting smaller chunks of data.
*/

#ifndef __DC_SQ_H
#define __DC_SQ_H

#include <kos/cdefs.h>
__BEGIN_DECLS

#include <stdint.h>
#include <dc/memory.h>

/** \brief   Mask dest to Store Queue area as address
    \ingroup store_queues

    This mask describes the MMU-off mapping. Use the pointer returned by
    sq_lock() when a caller can run with the MMU enabled.
*/
#define SQ_MASK_DEST_ADDR(dest) \
    (MEM_AREA_SQ_BASE | ((uintptr_t)(dest) & 0x03ffffe0))

/** \brief   Mask dest to Store Queue area as pointer
    \ingroup store_queues
*/
#define SQ_MASK_DEST(dest) \
    ((uint32_t *)(void *) SQ_MASK_DEST_ADDR(dest))

/** \brief  Lock Store Queues
    \ingroup store_queues

    Locks the store queues so that they cannot be used from another thread
    until unlocked.

    \warning
    This function is called automatically by the store queue API provided by KOS;
    however, it must be called manually when driving the SQs directly from outside
    of this API.

    A thread may acquire the lock recursively. Every recursive acquisition must
    be released in reverse order, and the MMU enable state must remain unchanged
    for the complete transaction.

    This API programs a physical destination (or its direct P1/P2 alias); it
    does not resolve arbitrary translated application pointers. The returned
    pointer belongs to this acquisition and must not be used while a nested
    acquisition is active. Unlock restores the outer mapping, not the contents
    of the two queues: finish submitting any pending data before nesting.

    \warning
    This operation may block and must not be called from interrupt context.

    \param  dest            The 32-byte-aligned destination address.
    \return                 The translated address that can be directly written
                            to, or NULL on error with errno set.

    \par Error Conditions:
    \em EINVAL - dest is NULL or is not 32-byte aligned. \n
    \em EPERM - called from interrupt context. \n
    \em EOVERFLOW - the recursion-state capacity is exhausted. \n
    \em EBUSY - MMU enablement differs from the outer recursive lock. \n

    \sa sq_unlock()
*/
uint32_t *sq_lock(void *dest);

/** \brief  Unlock Store Queues
    \ingroup store_queues

    Unlocks the store queues so that they can be used from any thread.

    \note
    sq_lock() should've already been called previously.

    \warning
    sq_lock() and sq_unlock() are called automatically by the store queue API provided
    by KOS; however, they must be called manually when driving the SQs directly from
    outside this API.

    \warning
    Calling this function from a thread that does not own the store queues is a
    programming error. It must not be called from interrupt context. Changing
    MMU enablement while locked is also unsupported.

    \sa sq_lock()
*/
void sq_unlock(void);

/** \brief  Wait for both Store Queues to complete
    \ingroup store_queues

    Wait for both store queues to complete by writing to SQ area. These writes
    overwrite one word in each queue; submit all pending data before waiting.
    Keep ownership until this call returns if completion is required before
    giving another thread access to the queues.

    \sa sq_lock()
*/
void sq_wait(void);

/** \brief  Write-back one Store Queue
    \ingroup store_queues

    Initiates write-back from SQ buffer to external memory.

    \param  src             The 32-byte-aligned store queue alias to flush.

    \sa sq_wait()
*/
static inline void sq_flush(void *src) {
    __asm__ __volatile__("pref @%0\n"
                         : /* No outputs */
                         : "r" (src)
                         : "memory"
    );
}

/** \brief   Copy a block of memory.
    \ingroup store_queues

    This function is similar to memcpy(), but uses the store queues for an
    explicitly aligned external-memory burst.

    \warning
    The dest pointer must be at least 32-byte aligned, the src pointer
    must be at least 4-byte aligned (8-byte aligned uses fast path),
    and n must be a multiple of 32!

    \param  dest            The address to copy to (32-byte aligned).
    \param  src             The address to copy from (at least 4-byte aligned).
    \param  n               The number of bytes to copy (multiple of 32).
    \return                 The original value of dest, or NULL on error with
                            errno set. A zero-length operation returns dest.

    \sa sq_fast_cpy()
*/
void *sq_cpy(void *dest, const void *src, size_t n);

/** \brief   Copy a block of memory.
    \ingroup store_queues

    This function is similar to sq_cpy() but expects the user to lock/unlock
    the store queues before and after as well as having different requirements
    for the params.

    \warning
    The dest pointer must be at least 32-byte aligned that already has been
    masked by SQ_MASK_DEST(), the src pointer must be at least 8-byte aligned,
    and n must be the number of 32-byte blocks you want to copy.

    \param  dest            The store queue address to copy to (32-byte aligned).
    \param  src             The address to copy from (8-byte aligned).
    \param  n               The number of 32-byte blocks to copy.
    \return                 The original value of dest.

    \sa sq_cpy()
 */
void *sq_fast_cpy(void *dest, const void *src, size_t n);

/** \brief   Set a block of memory to an 8-bit value.
    \ingroup store_queues

    This function is similar to calling memset(), but uses the store queues to
    do its work.

    \warning
    The dest pointer must be a 32-byte aligned with n being a multiple of 32,
    and only the low 8-bits are used from c.

    \param  dest            The address to begin setting at (32-byte aligned).
    \param  c               The value to set (in the low 8-bits).
    \param  n               The number of bytes to set (multiple of 32).
    \return                 The original value of dest, or NULL on error with
                            errno set. A zero-length operation returns dest.

    \sa sq_set16(), sq_set32()
*/
void *sq_set(void *dest, uint32_t c, size_t n);

/** \brief   Set a block of memory to a 16-bit value.
    \ingroup store_queues

    This function repeats the low 16-bit pattern through the destination using
    the store queues.

    \warning
    The dest pointer must be a 32-byte aligned with n being a multiple of 32,
    and only the low 16-bits are used from c.

    \param  dest            The address to begin setting at (32-byte aligned).
    \param  c               The value to set (in the low 16-bits).
    \param  n               The number of bytes to set (multiple of 32).
    \return                 The original value of dest, or NULL on error with
                            errno set. A zero-length operation returns dest.

    \sa sq_set(), sq_set32()
*/
void *sq_set16(void *dest, uint32_t c, size_t n);

/** \brief   Set a block of memory to a 32-bit value.
    \ingroup store_queues

    This function repeats the 32-bit pattern through the destination using the
    store queues.

    \warning
    The dest pointer must be a 32-byte aligned with n being a multiple of 32!

    \param  dest            The address to begin setting at (32-byte aligned).
    \param  c               The value to set (all 32-bits).
    \param  n               The number of bytes to set (multiple of 32).
    \return                 The original value of dest, or NULL on error with
                            errno set. A zero-length operation returns dest.

    \sa sq_set(), sq_set16()
*/
void *sq_set32(void *dest, uint32_t c, size_t n);

/** \brief   Clear a block of memory.
    \ingroup store_queues

    This function is similar to calling memset() with a value to set of 0, but
    uses the store queues to do its work.

    \warning
    The dest pointer must be a 32-byte aligned with n being a multiple of 32!

    \param  dest            The address to begin clearing at (32-byte aligned).
    \param  n               The number of bytes to clear (multiple of 32).

    \note If the underlying store-queue operation fails, no further writes are
          issued and errno records the failure; this legacy void interface
          cannot return it directly.
*/
void sq_clr(void *dest, size_t n);


__END_DECLS

#endif
