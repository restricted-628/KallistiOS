#ifndef KOSDEC_SFD_PLAYER_DISC_INTERNAL_H
#define KOSDEC_SFD_PLAYER_DISC_INTERNAL_H
#include "player_file_internal.h"
#include <kosdec/sfd_disc_file.h>
#include <dc/fs_iso9660.h>

extern const struct kosdec_sfd_file_ops kosdec_sfd_private_disc_ops;
int kosdec_sfd_private_disc_open(const char *path, file_t *fd, uint32_t *size);
bool kosdec_sfd_private_disc_idle(const struct kosdec_sfd_disc_file *file);
bool kosdec_sfd_private_disc_read_end(const struct kosdec_sfd_disc_file *file);
void kosdec_sfd_private_disc_attach(struct kosdec_sfd_disc_file *file, file_t fd,
    uint32_t size, bool owned);
void kosdec_sfd_private_disc_attach_range(struct kosdec_sfd_disc_file *file,
    file_t fd, uint32_t bytes);
void kosdec_sfd_private_disc_attach_vfs(struct kosdec_sfd_disc_file *file,
    file_t fd, uint32_t bytes);
int kosdec_sfd_private_disc_prefetch(struct kosdec_sfd_disc_file *file);
#endif
