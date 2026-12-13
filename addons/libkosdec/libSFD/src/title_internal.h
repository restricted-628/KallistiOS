#ifndef KOSDEC_SFD_TITLE_INTERNAL_H
#define KOSDEC_SFD_TITLE_INTERNAL_H

#include <kosdec/sfd_workspace.h>

struct sfd_checkpoint;
enum kosdec_sfd_player_result sfd_player_service_checked(struct kosdec_sfd_player *player,
    union kosdec_sfd_player_output *output, const struct sfd_checkpoint *checkpoint);

bool sfd_player_set_clock_skip(struct kosdec_sfd_player *player, bool qualified, uint64_t pts);
bool sfd_player_is_linked_program(const struct kosdec_sfd_player *player);
bool sfd_player_enable_linked_read_ahead(struct kosdec_sfd_player *player);
size_t sfd_player_linked_video_segment(const struct kosdec_sfd_player *player);
enum kosdec_sfd_player_result sfd_player_service_linked_input(struct kosdec_sfd_player *player,
    union kosdec_sfd_player_output *output);
bool sfd_player_linked_input_end(const struct kosdec_sfd_player *player);
void sfd_player_begin_destroy(struct kosdec_sfd_player *player);
void sfd_present_begin_destroy(struct kosdec_sfd_present *present);

#endif
