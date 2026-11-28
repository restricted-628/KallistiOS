/* Copyright (C) 2026 Joseph Black */
/* Optional direct ISO9660 file input for libSFD on KOS Experimental. */
#ifndef KOSDEC_SFD_DISC_FILE_H
#define KOSDEC_SFD_DISC_FILE_H
#include <kosdec/sfd_player.h>

#ifdef __cplusplus
extern "C" {
#endif

struct kosdec_sfd_disc_file;

size_t kosdec_sfd_disc_file_workspace_size(void);
size_t kosdec_sfd_disc_file_workspace_alignment(void);

/* Initialize unused or successfully retired storage. The DMA staging span
   is 32-byte aligned, 2048..32768 bytes, in whole 2048-byte sectors. It
   must not overlap the input queue, decoder or any other title storage.
   Keep both pieces of storage alive until player stop or natural DONE.
   The ordinary owner thread serializes all operations. */
struct kosdec_sfd_disc_file *kosdec_sfd_disc_file_init(void *workspace, size_t bytes,
    void *staging, size_t staging_bytes, uint32_t timeout_ms);

/* Open a contiguous regular file on the direct ISO9660 mount. The caller
   provides the normal player input queue. Accepts the same program and
   raw MPEG video formats as the VFS file entry point. Metadata lookup can
   block. Payload service submits and polls one asynchronous request at a
   time. BIOS mounts return ENOTSUP. The adapter never selects a backend.
   Preflight failures preserve the bound title. A valid replacement can
   return BUSY while the former source retires. Retry on the same owner.
   After an accepted start keep the private descriptor and staging owned
   until natural DONE, successful stop or successful source replacement. */
enum kosdec_sfd_player_result kosdec_sfd_player_start_disc_file(
    struct kosdec_sfd_player *player, struct kosdec_sfd_disc_file *file, const char *path);

#ifdef __cplusplus
}
#endif
#endif
