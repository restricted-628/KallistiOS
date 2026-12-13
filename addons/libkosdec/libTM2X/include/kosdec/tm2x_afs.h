/* Copyright (C) 2026 Joseph Black */
#ifndef KOSDEC_TM2X_AFS_H
#define KOSDEC_TM2X_AFS_H

#include <kosdec/afs.h>
#include <kosdec/tm2x_avi.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Open one resolved AVI member without extracting it. The immutable member,
    archive and synchronous provider are borrowed until the last reader or
    player closes. Returns zero on success. Link -lTM2X -lAFS. */
int kosdec_tm2x_open_afs(kosdec_tm2x_avi_t *avi, struct kosdec_afs_member *member);

#ifdef __cplusplus
}
#endif
#endif
