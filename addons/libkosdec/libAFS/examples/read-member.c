/* Copyright (C) 2026 Joseph Black */
#include <kosdec/afs.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Synthetic unnamed AFS: ordinal 0 is empty; ordinal 1 is "KOS". */
static const uint8_t image[2051] = {
    'A', 'F', 'S', 0, 2, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 8, 0, 0, 3, 0, 0, 0,
    [2048] = 'K', 'O', 'S'
};

static ptrdiff_t read_at(void *context, uint64_t offset, void *dst, size_t count) {
    (void)context;
    if(offset >= sizeof(image))
        return 0;
    const size_t left = sizeof(image) - (size_t)offset;
    if(count > left)
        count = left;
    memcpy(dst, image + (size_t)offset, count);
    return (ptrdiff_t)count;
}

int main(void) {
    struct kosdec_afs archive;
    struct kosdec_afs_member member;
    char buffer[8];
    size_t used;

    /* The archive and its backing bytes outlive the returned member. */
    if(kosdec_afs_open(&archive, read_at, NULL, sizeof(image)) != KOSDEC_AFS_OK ||
       kosdec_afs_get(&archive, 1, &member) != KOSDEC_AFS_OK ||
       kosdec_afs_read(&member, 0, buffer, sizeof(buffer), &used) != KOSDEC_AFS_OK ||
       used != 3 || memcmp(buffer, "KOS", used) != 0) {
        fputs("AFS example failed\n", stderr);
        return EXIT_FAILURE;
    }

    /* The larger destination did not read past this member's three bytes. */
    printf("AFS member 1: %.*s (%zu bytes)\n", (int)used, buffer, used);
    return EXIT_SUCCESS;
}
