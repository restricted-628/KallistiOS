/* Copyright (C) 2026 Joseph Black */
/* Video-only elementary-stream playlist for direct ISO9660 and VFS files. */
#ifndef KOSDEC_SFD_MPV_PLAYLIST_H
#define KOSDEC_SFD_MPV_PLAYLIST_H
#include <kosdec/sfd_disc_file.h>

#ifdef __cplusplus
extern "C" {
#endif

#define KOSDEC_SFD_MPV_PLAYLIST_MAX_FILES 16u
struct kosdec_sfd_mpv_playlist;

size_t kosdec_sfd_mpv_playlist_workspace_size(void);
size_t kosdec_sfd_mpv_playlist_workspace_alignment(void);

/* Borrow a stopped player with an input queue and two idle disc inputs.
   All mutable workspaces and buffers must be disjoint. Only the playlist
   may drive the player or either input until checked playlist stop.
   All operations run on the same ordinary owner thread. */
struct kosdec_sfd_mpv_playlist *kosdec_sfd_mpv_playlist_init(void *workspace, size_t bytes,
    struct kosdec_sfd_player *player, struct kosdec_sfd_disc_file *first,
    struct kosdec_sfd_disc_file *next);

/* Retain an open, independently decodable MPV file in FIFO order. 320x240
   MPEG-1 at 30000/1001 or 30 FPS, with a complete sequence end. Returns
   positive errno on failure, leaving the queue unchanged. File lookup and
   header/footer probes may block. New files can be registered during play
   and after a release request until the playlist reports DONE. */
int kosdec_sfd_mpv_playlist_entry_file(struct kosdec_sfd_mpv_playlist *playlist, const char *path);

/* Register the same MPV profile through a seekable VFS descriptor.
   Each service turn can read synchronously. Direct and VFS entries
   can share a playlist. The selected provider is explicit. */
int kosdec_sfd_mpv_playlist_entry_vfs_file(struct kosdec_sfd_mpv_playlist *playlist, const char *path);

/* Includes an active file until its final read is validated and retired.
   At read end, repeat places that file at the back of the queue. */
size_t kosdec_sfd_mpv_playlist_count(const struct kosdec_sfd_mpv_playlist *playlist);
bool kosdec_sfd_mpv_playlist_set_repeat(struct kosdec_sfd_mpv_playlist *playlist, bool repeat);

/* Start a linked playlist, including one with no files yet. An empty
   running playlist waits for a new file
   or a release request. Returns positive errno on failure. */
int kosdec_sfd_mpv_playlist_start(struct kosdec_sfd_mpv_playlist *playlist);
/* Replace the current playlist with one repeating file and a fresh
   timeline. EBUSY means return the picture loan. EAGAIN means retry
   replacement after checked input retirement. The replacement path is
   opened only after the old playlist has stopped. */
int kosdec_sfd_mpv_playlist_start_repeat(struct kosdec_sfd_mpv_playlist *playlist, const char *path);

/* Request natural end when the running playlist drains. A file already
   queued remains eligible, and repeat keeps requeuing files until the
   caller separately disables it. */
bool kosdec_sfd_mpv_playlist_release(struct kosdec_sfd_mpv_playlist *playlist);

/* VIDEO borrows a picture until release_picture. Its index and 90 kHz PTS
   advance across transitions. Use one presenter timeline for the entire
   playlist. DONE follows release and the final source retirement.
   NEED_INPUT requests another service turn or a new file when the
   unsealed playlist has drained. After ERROR inspect last_error
   and use checked stop to release descriptors and staging. */
enum kosdec_sfd_player_result kosdec_sfd_mpv_playlist_service(
    struct kosdec_sfd_mpv_playlist *playlist, struct kosdec_sfd_mpeg_frame *out);
enum kosdec_sfd_player_result kosdec_sfd_mpv_playlist_release_picture(
    struct kosdec_sfd_mpv_playlist *playlist);
int kosdec_sfd_mpv_playlist_last_error(const struct kosdec_sfd_mpv_playlist *playlist);

/* EBUSY means an outstanding frame must be released. EAGAIN means transport
   retirement is pending. Keep all inputs alive until stop returns zero. */
int kosdec_sfd_mpv_playlist_stop(struct kosdec_sfd_mpv_playlist *playlist);

#ifdef __cplusplus
}
#endif
#endif
