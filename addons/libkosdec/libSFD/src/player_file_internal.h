#ifndef KOSDEC_SFD_PLAYER_FILE_INTERNAL_H
#define KOSDEC_SFD_PLAYER_FILE_INTERNAL_H
#include <kosdec/sfd_player.h>

/* The async file adapter is a separate archive object. The core retains a
   file binding through checked retirement without knowing its transport. */
typedef int (*kosdec_sfd_file_read)(void *file, uint8_t *out, size_t room,
    size_t *bytes, bool *eof);

struct kosdec_sfd_file_ops {
    kosdec_sfd_file_read read;
    int (*close)(void *file);
};

enum kosdec_sfd_player_result kosdec_sfd_private_file_ready(
    struct kosdec_sfd_player *player, const char *path);
enum kosdec_sfd_player_result kosdec_sfd_private_start_file(
    struct kosdec_sfd_player *player, void *file, const struct kosdec_sfd_file_ops *ops);
enum kosdec_sfd_player_result kosdec_sfd_private_start_mpv(
    struct kosdec_sfd_player *player, void *file, const struct kosdec_sfd_file_ops *ops,
    uint32_t video_bytes, uint64_t start_pts);
uint64_t kosdec_sfd_private_player_mpv_next_pts(const struct kosdec_sfd_player *player);
#endif
