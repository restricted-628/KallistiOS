#ifndef KOSDEC_SFD_MPV_PLAYLIST_INTERNAL_H
#define KOSDEC_SFD_MPV_PLAYLIST_INTERNAL_H
#include <kosdec/sfd_mpv_playlist.h>

struct kosdec_sfd_mpv_range {
    uint64_t archive_bytes;
    uint32_t offset, bytes;
};

int kosdec_sfd_private_mpv_entry_ready(const struct kosdec_sfd_mpv_playlist *playlist);
int kosdec_sfd_private_mpv_entry_range(struct kosdec_sfd_mpv_playlist *playlist, const char *path,
    const struct kosdec_sfd_mpv_range *range, bool vfs);
#endif
