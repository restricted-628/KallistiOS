#ifndef KOSDEC_SFD_WORKSPACE_INTERNAL_H
#define KOSDEC_SFD_WORKSPACE_INTERNAL_H

#include <kosdec/sfd_workspace.h>

static inline bool sfd_workspace_take(struct kosdec_sfd_workspace_requirements *layout,
    size_t bytes, size_t alignment, size_t *offset) {
    size_t residue = layout->bytes % alignment;
    size_t padding = residue ? alignment - residue : 0;
    if(padding > SIZE_MAX - layout->bytes || bytes > SIZE_MAX - layout->bytes - padding)
        return false;
    *offset = layout->bytes + padding;
    layout->bytes = *offset + bytes;
    if(layout->alignment < alignment)
        layout->alignment = alignment;
    return true;
}

static inline bool sfd_workspace_span_valid(const void *base, size_t bytes,
    size_t required, size_t alignment) {
    uintptr_t address = (uintptr_t)base;
    return base && bytes >= required && !(address % alignment) &&
           required - 1 <= UINTPTR_MAX - address;
}

static inline bool sfd_workspace_storage_valid(const struct kosdec_sfd_title_storage *storage,
    const struct kosdec_sfd_workspace_requirements *layout) {
    if(!storage || !sfd_workspace_span_valid(storage->memory, storage->bytes,
       layout->bytes, layout->alignment))
        return false;
    if(!layout->decoder_bytes)
        return !storage->decoder_memory && !storage->decoder_bytes;
    if(!sfd_workspace_span_valid(storage->decoder_memory, storage->decoder_bytes,
       layout->decoder_bytes, layout->decoder_alignment))
        return false;

    uintptr_t base = (uintptr_t)storage->memory, decoder = (uintptr_t)storage->decoder_memory;
    return base <= decoder ? decoder - base >= layout->bytes : base - decoder >= layout->decoder_bytes;
}

#endif
