/* Copyright (C) 2026 Joseph Black */
/* Optional resident-AFS registration for the direct MPV playlist. */
#ifndef KOSDEC_SFD_MPV_AFS_H
#define KOSDEC_SFD_MPV_AFS_H
#include <kosdec/afs.h>
#include <kosdec/sfd_mpv_playlist.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resolve the selected partition's filename and directory token to a VFS
   path for the same immutable archive represented by its resident table.
   Return zero with a path valid through registration, or a positive errno.
   Never reenter the playlist or mutate the registry from this callback. */
typedef int (*kosdec_sfd_mpv_archive_path_fn)(void *context, const char *filename,
    void *directory, const char **path);

/* Resolve a resident ordinal, including sparse overlay fallback, and
   enqueue its exact nonempty, sector-aligned MPV span. With no resolver
   the partition must use the default directory token (NULL) and filename
   must already resolve through the VFS. Registration owns a new archive
   descriptor. Registry and resolver storage may be released afterwards.
   This may block while opening and probing the member. Link with libAFS.
   Returns zero or positive errno, with the former queue kept on error. */
int kosdec_sfd_mpv_playlist_entry_afs(struct kosdec_sfd_mpv_playlist *playlist,
    const struct kosdec_afs_registry *registry, unsigned partition_id, uint32_t member_id,
    kosdec_sfd_mpv_archive_path_fn resolve, void *context);

/* Register the same resident member through a seekable VFS descriptor.
   Payload reads are bounded by the exact member and may block. */
int kosdec_sfd_mpv_playlist_entry_vfs_afs(struct kosdec_sfd_mpv_playlist *playlist,
    const struct kosdec_afs_registry *registry, unsigned partition_id, uint32_t member_id,
    kosdec_sfd_mpv_archive_path_fn resolve, void *context);

#ifdef __cplusplus
}
#endif
#endif
