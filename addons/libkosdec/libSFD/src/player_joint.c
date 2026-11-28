/* Copyright (C) 2026 Joseph Black */

#include "player_joint_internal.h"
#include <errno.h>

static int joint_error(enum kosdec_adx_joint_status status) {
    switch(status) {
    case KOSDEC_ADX_JOINT_OK: return 0;
    case KOSDEC_ADX_JOINT_BUSY: return EBUSY;
    case KOSDEC_ADX_JOINT_LIMIT: return ENOSPC;
    default: return EIO;
    }
}

static int get_window(struct kosdec_adx_joint *joint,
    struct kosdec_adx_chunk *chunk, bool *eof) {
    struct kosdec_adx_joint_info info;
    enum kosdec_adx_joint_status status = kosdec_adx_joint_query(joint, &info);
    if(status != KOSDEC_ADX_JOINT_OK)
        return joint_error(status);
    if(info.borrowed[KOSDEC_ADX_JOINT_DATA])
        return EBUSY;
    *eof = info.sealed && !info.available[KOSDEC_ADX_JOINT_DATA];
    if(!info.available[KOSDEC_ADX_JOINT_DATA])
        return 0;
    /* A whole queue head carries its own node, including in SEPARATE mode. */
    size_t request = info.kind == KOSDEC_ADX_JOINT_QUEUE ?
        info.contiguous[KOSDEC_ADX_JOINT_DATA] : 2048;
    return joint_error(kosdec_adx_joint_get(joint, KOSDEC_ADX_JOINT_DATA, request, chunk));
}

static int settle_window(struct kosdec_adx_chunk *chunk, size_t *consumed) {
    if(!chunk->bytes)
        return 0;

    struct kosdec_adx_chunk prefix, suffix;
    kosdec_adx_chunk_split(chunk, *consumed, &prefix, &suffix);
    if(suffix.bytes) {
        int error = joint_error(kosdec_adx_joint_unget(chunk->owner, &suffix));
        if(error)
            return error;
        /* A retry must never return the same suffix twice. */
        *chunk = prefix;
    }
    if(prefix.bytes) {
        int error = joint_error(kosdec_adx_joint_put(prefix.owner, &prefix));
        if(error)
            return error;
    }
    *chunk = (struct kosdec_adx_chunk){0};
    return 0;
}

static int settle_queue(struct kosdec_adx_chunk *chunk, size_t *consumed) {
    if(!chunk->bytes)
        return 0;

    struct kosdec_adx_chunk prefix, suffix;
    kosdec_adx_chunk_split(chunk, *consumed, &prefix, &suffix);

    /* Leave the outstanding node with the unread suffix. A split can use a
       spare node for FREE, while the final suffix return reuses its node. */
    int error = joint_error(kosdec_adx_joint_put(chunk->owner, &prefix));
    if(error)
        return error == ENOSPC ? EAGAIN : error;
    *chunk = suffix;
    *consumed = 0;
    if(!suffix.bytes)
        return 0;
    error = joint_error(kosdec_adx_joint_unget(suffix.owner, &suffix));
    if(!error)
        *chunk = (struct kosdec_adx_chunk){0};
    return error;
}

static int owned_ready(struct kosdec_adx_joint *joint, size_t owned_data) {
    struct kosdec_adx_joint_info info;
    enum kosdec_adx_joint_status status = kosdec_adx_joint_query(joint, &info);
    if(status != KOSDEC_ADX_JOINT_OK)
        return joint_error(status);
    if(info.borrowed[KOSDEC_ADX_JOINT_FREE] || info.borrowed[KOSDEC_ADX_JOINT_DATA] != owned_data)
        return EBUSY;
    return 0;
}

static int reset_owned(struct kosdec_adx_joint *joint, struct kosdec_adx_chunk *chunk,
    size_t consumed) {
    int error = owned_ready(joint, chunk->bytes);
    if(!error)
        error = settle_window(chunk, &consumed);
    return error ? error : joint_error(kosdec_adx_joint_reset(joint));
}

static int fill_file(struct kosdec_adx_joint *joint, kosdec_sfd_file_read read_file,
    void *file, bool *finished) {
    struct kosdec_adx_chunk chunk;
    enum kosdec_adx_joint_status status =
        kosdec_adx_joint_get(joint, KOSDEC_ADX_JOINT_FREE, 2048, &chunk);
    if(status != KOSDEC_ADX_JOINT_OK || !chunk.bytes)
        return joint_error(status);
    size_t bytes = 0;
    bool eof = false;
    int error = read_file(file, chunk.data, chunk.bytes, &bytes, &eof);
    if(error && error != EAGAIN)
        bytes = 0;
    if(bytes > chunk.bytes) {
        error = EIO;
        bytes = 0;
    }
    /* The provider writes only during this call; async DMA owns its own staging. */
    struct kosdec_adx_chunk prefix, suffix;
    status = kosdec_adx_chunk_split(&chunk, bytes, &prefix, &suffix);
    if(status == KOSDEC_ADX_JOINT_OK)
        status = kosdec_adx_joint_unget(joint, &suffix);
    if(status == KOSDEC_ADX_JOINT_OK)
        status = kosdec_adx_joint_put(joint, &prefix);
    if(status != KOSDEC_ADX_JOINT_OK)
        return joint_error(status);
    if(error && error != EAGAIN)
        return error;
    if(eof && !error) {
        status = kosdec_adx_joint_finish(joint);
        if(status == KOSDEC_ADX_JOINT_OK)
            *finished = true;
    }
    return joint_error(status);
}

static int close_input_joint(struct kosdec_adx_joint *joint) {
    return joint_error(kosdec_adx_joint_close(joint));
}

static const struct kosdec_sfd_joint_ops ops = {
    .get = get_window,
    .settle = settle_window,
    .owned_ready = owned_ready,
    .close_owned = close_input_joint,
    .fill_file = fill_file,
    .reset_owned = reset_owned
};

static const struct kosdec_sfd_joint_ops queue_ops = {
    .get = get_window,
    .settle = settle_queue
};

static int init_input_joint(struct kosdec_adx_joint *joint, void *queue, size_t bytes) {
    return kosdec_adx_joint_ring_init(joint, queue, bytes, 0) == KOSDEC_ADX_JOINT_OK ? 0 : EINVAL;
}

struct kosdec_adx_joint *kosdec_sfd_player_get_input_joint(struct kosdec_sfd_player *player) {
    return kosdec_sfd_private_get_input_joint(player, init_input_joint, &ops);
}

static enum kosdec_sfd_player_result start_joint(struct kosdec_sfd_player *player,
    struct kosdec_adx_joint *joint, enum sfd_joint_input input) {
    struct kosdec_adx_joint_info info;
    if(!player || !joint || kosdec_adx_joint_query(joint, &info) != KOSDEC_ADX_JOINT_OK)
        return KOSDEC_SFD_PLAYER_INVALID;
    if(info.kind != KOSDEC_ADX_JOINT_MEMORY && info.kind != KOSDEC_ADX_JOINT_RING &&
       info.kind != KOSDEC_ADX_JOINT_QUEUE) {
        errno = ENOTSUP;
        return KOSDEC_SFD_PLAYER_ERROR;
    }
    if(info.borrowed[KOSDEC_ADX_JOINT_DATA])
        return KOSDEC_SFD_PLAYER_BUSY;

    return kosdec_sfd_private_start_joint(player, joint,
        info.kind == KOSDEC_ADX_JOINT_QUEUE ? &queue_ops : &ops, input);
}

enum kosdec_sfd_player_result kosdec_sfd_player_start_joint(
    struct kosdec_sfd_player *player, struct kosdec_adx_joint *joint) {
    return start_joint(player, joint, SFD_JOINT_SINGLE_PROGRAM);
}

enum kosdec_sfd_player_result kosdec_sfd_player_start_linked_mpv_joint(
    struct kosdec_sfd_player *player, struct kosdec_adx_joint *joint) {
    return start_joint(player, joint, SFD_JOINT_LINKED_MPV);
}

enum kosdec_sfd_player_result kosdec_sfd_player_start_linked_program_joint(
    struct kosdec_sfd_player *player, struct kosdec_adx_joint *joint) {
    return start_joint(player, joint, SFD_JOINT_LINKED_PROGRAM);
}
