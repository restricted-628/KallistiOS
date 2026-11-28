#ifndef KOSDEC_SFD_PLAYER_JOINT_INTERNAL_H
#define KOSDEC_SFD_PLAYER_JOINT_INTERNAL_H

#include <kosdec/adx_joint.h>
#include "player_file_internal.h"

/* Keep native joint calls in a separate archive object. Ordinary player
   consumers do not need to link libADX. */
struct kosdec_sfd_joint_ops {
    int (*get)(struct kosdec_adx_joint *, struct kosdec_adx_chunk *, bool *eof);
    int (*settle)(struct kosdec_adx_chunk *, size_t *consumed);
    int (*owned_ready)(struct kosdec_adx_joint *, size_t owned_data);
    int (*close_owned)(struct kosdec_adx_joint *);
    int (*fill_file)(struct kosdec_adx_joint *, kosdec_sfd_file_read, void *, bool *eof);
    int (*reset_owned)(struct kosdec_adx_joint *, struct kosdec_adx_chunk *, size_t consumed);
};

enum sfd_joint_input {
    SFD_JOINT_SINGLE_PROGRAM, SFD_JOINT_LINKED_MPV, SFD_JOINT_LINKED_PROGRAM
};

struct kosdec_adx_joint *kosdec_sfd_private_get_input_joint(
    struct kosdec_sfd_player *, int (*init)(struct kosdec_adx_joint *, void *, size_t),
    const struct kosdec_sfd_joint_ops *);
enum kosdec_sfd_player_result kosdec_sfd_private_start_joint(
    struct kosdec_sfd_player *player, struct kosdec_adx_joint *joint,
    const struct kosdec_sfd_joint_ops *ops, enum sfd_joint_input input);

#endif
