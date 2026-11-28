/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_mpv_afs.h>
#include "mpv_playlist_internal.h"
#include <errno.h>

static int entry_afs(struct kosdec_sfd_mpv_playlist *playlist,
    const struct kosdec_afs_registry *registry, unsigned partition_id, uint32_t member_id,
    kosdec_sfd_mpv_archive_path_fn resolve, void *context, bool vfs) {
    int error = kosdec_sfd_private_mpv_entry_ready(playlist);
    if(error)
        return error;

    struct kosdec_afs_member member;
    enum kosdec_afs_status result = kosdec_afs_partition_open(registry, partition_id, member_id, &member);
    if(result != KOSDEC_AFS_OK)
        return result == KOSDEC_AFS_NOT_FOUND ? ENOENT : EINVAL;
    if(!member.bytes)
        return ENODATA;

    struct kosdec_afs_sector_range location;
    result = kosdec_afs_partition_sector_range(registry, partition_id, member_id, &location);
    if(result != KOSDEC_AFS_OK)
        return result == KOSDEC_AFS_UNSUPPORTED ? ENOTSUP : EINVAL;

    const char *path = location.filename;
    if(resolve) {
        path = NULL;
        error = resolve(context, location.filename, location.directory, &path);
        if(error)
            return error > 0 ? error : EIO;
    } else if(location.directory)
        return ENOTSUP;
    if(!path || !*path)
        return EINVAL;

    const struct kosdec_sfd_mpv_range range = {
        .archive_bytes = member.archive->bytes, .offset = member.offset, .bytes = member.bytes
    };
    return kosdec_sfd_private_mpv_entry_range(playlist, path, &range, vfs);
}


int kosdec_sfd_mpv_playlist_entry_afs(struct kosdec_sfd_mpv_playlist *playlist,
    const struct kosdec_afs_registry *registry, unsigned partition_id, uint32_t member_id,
    kosdec_sfd_mpv_archive_path_fn resolve, void *context) {
    return entry_afs(playlist, registry, partition_id, member_id, resolve, context, false);
}

int kosdec_sfd_mpv_playlist_entry_vfs_afs(struct kosdec_sfd_mpv_playlist *playlist,
    const struct kosdec_afs_registry *registry, unsigned partition_id, uint32_t member_id,
    kosdec_sfd_mpv_archive_path_fn resolve, void *context) {
    return entry_afs(playlist, registry, partition_id, member_id, resolve, context, true);
}
