/* KallistiOS ##version##

   dc/pvr/pvr_mem.h
   Copyright (C) 2002 Megan Potter
   Copyright (C) 2014 Lawrence Sebald
   Copyright (C) 2023 Ruslan Rostovtsev
   Copyright (C) 2024 Falco Girgis
   Copyright (C) 2026 Joseph Black
*/

/** \file       dc/pvr/pvr_mem.h
    \brief      VRAM Management and Access
    \ingroup    pvr_vram

    \author Megan Potter
    \author Roger Cattermole
    \author Paul Boese
    \author Brian Paul
    \author Lawrence Sebald
    \author Benoit Miller
    \author Ruslan Rostovtsev
    \author Falco Girgis
    \author Joseph Black
*/

#ifndef __DC_PVR_PVR_MEM_H
#define __DC_PVR_PVR_MEM_H

#include <stddef.h>
#include <stdint.h>

#include <kos/cdefs.h>
__BEGIN_DECLS

/** \defgroup pvr_vram   VRAM
    \brief               Video memory access and management
    \ingroup             pvr
*/

/** \brief   PVR texture memory pointer.
    \ingroup pvr_vram

    Unlike the old "TA" system, PVR pointers in the new system are actually SH-4
    compatible pointers and can be used directly in place of ta_txr_map().

    Not that anyone probably even remembers the old TA system anymore...
*/
typedef void *pvr_ptr_t;

/** \defgroup pvr_mem_reservations Contiguous reservations
    \brief                            Checked caller-owned VRAM ranges
    \ingroup                          pvr_mem_mgmt
    @{
*/

/** \brief One caller-owned contiguous allocation from the PVR memory pool.

    The object owns exactly one pvr_mem_malloc() allocation. It may be divided
    into checked non-owning slices, but does not retain slice metadata or track
    renderer use. Do not copy a live reservation because its allocation must
    have exactly one owner.
*/
typedef struct pvr_mem_reservation {
    pvr_ptr_t base;  /**< First byte of the 32-byte-aligned allocation. */
    size_t capacity; /**< Bytes owned beginning at \a base. */
} pvr_mem_reservation_t;

/** \brief Allocate one contiguous range from the established VRAM allocator.

    The destination changes only on success. Release an existing live
    reservation before reusing its object.

    \return 0 on success, or -1 with errno set.
*/
int pvr_mem_reservation_alloc(pvr_mem_reservation_t *reservation,
                              size_t byte_size);

/** \brief Resolve one aligned subrange without recording suballocation state.

    `alignment` must be a power of two of at least eight. Alignments above the
    allocator's 32-byte guarantee succeed only when the resolved absolute
    address happens to meet them. The complete nonzero range must fit in the
    reservation. Overlap policy remains caller-owned, so applications should
    normally obtain offsets from a bounded layout planner. The destination
    pointer is cleared on failure.

    \return 0 on success, or -1 with errno set.
*/
int pvr_mem_reservation_get(const pvr_mem_reservation_t *reservation,
                            size_t offset, size_t byte_size,
                            size_t alignment, pvr_ptr_t *slice);

/** \brief Free the reservation's single allocation and clear the object.

    Clear every non-owning surface descriptor bound into this range before
    release. As with pvr_mem_free(), the reservation must still describe the
    allocation returned by its allocator.
*/
void pvr_mem_reservation_release(pvr_mem_reservation_t *reservation);

/** @} */

/** \defgroup pvr_mem_mgmt   Allocator
    \brief                   Memory management API for VRAM
    \ingroup                 pvr_vram

    PVR memory management in KOS uses a modified dlmalloc; see the
    source file pvr_mem_core.c for more info.
*/

/** \brief   Allocate a chunk of memory from texture space.
    \ingroup pvr_mem_mgmt

    This function acts as the memory allocator for the PVR texture RAM pool. It
    acts exactly as one would expect a malloc() function to act, returning a
    normal pointer that can be directly written to if one desires to do so. All
    allocations will be aligned to a 32-byte boundary.

    \param  size            The amount of memory to allocate

    \return                 A pointer to the memory on success, NULL on error
*/
pvr_ptr_t pvr_mem_malloc(size_t size);

/** \brief   Free a block of allocated memory in the PVR RAM pool.
    \ingroup pvr_mem_mgmt

    This function frees memory previously allocated with pvr_mem_malloc().

    \param  chunk           The location of the start of the block to free
*/
void pvr_mem_free(pvr_ptr_t chunk);

/** \brief   Return the number of bytes available still in the PVR RAM pool.
    \ingroup pvr_mem_mgmt

    \return                 The number of bytes available
*/
size_t pvr_mem_available(void);

/** Free space at one instant in the default texture heap. */
typedef struct pvr_mem_pressure {
    size_t available;       /**< Aggregate free bytes, including the unclaimed tail. */
    size_t largest_payload; /**< Largest request pvr_mem_malloc() can admit. */
} pvr_mem_pressure_t;

/** Query the 32-byte-aligned allocator without modifying the heap.
    This diagnostic walks the heap under its allocator lock. The result does
    not reserve space. A custom allocator should override this function too.
    Returns zero on success, or -1 with errno set (EINVAL, ENODEV or EBUSY). */
int pvr_mem_get_pressure(pvr_mem_pressure_t *out);

/** \brief   Reset the PVR RAM pool.
    \ingroup pvr_mem_mgmt

    This will essentially free any blocks allocated within the pool. There's
    generally not many good reasons for doing this.
*/
void pvr_mem_reset(void);

/** \brief   Set the PVR RAM base address.
    \ingroup pvr_mem_mgmt

    This sets the base address for texture allocations.
    pvr_mem_reset should be called after calling this function.
*/
void pvr_mem_initialize(pvr_ptr_t pvr_texture_base, size_t available_memory);

/** \brief   Print the list of allocated blocks in the PVR RAM pool.
    \ingroup pvr_mem_mgmt

    This function only works if you've enabled KM_DBG in pvr_mem.c.
*/
void pvr_mem_print_list(void);

/** \brief   Print statistics about the PVR RAM pool.
    \ingroup pvr_mem_mgmt

    This prints out statistics like what malloc_stats() provides. Also, if
    KM_DBG is enabled in pvr_mem.c, it prints the list of allocated blocks.
*/
void pvr_mem_stats(void);

__END_DECLS

#endif /* __DC_PVR_PVR_MEM_H */
