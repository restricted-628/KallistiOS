#ifndef KOSDEC_SFD_TITLE_INTERNAL_H
#define KOSDEC_SFD_TITLE_INTERNAL_H

#include <kosdec/sfd_workspace.h>

bool sfd_player_set_clock_skip(struct kosdec_sfd_player *player, bool qualified, uint64_t pts);
void sfd_player_begin_destroy(struct kosdec_sfd_player *player);
void sfd_present_begin_destroy(struct kosdec_sfd_present *present);

#endif
