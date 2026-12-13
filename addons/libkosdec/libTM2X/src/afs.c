/* Copyright (C) 2026 Joseph Black */
#include <kosdec/tm2x_afs.h>

static int member_read(void *user, uint32_t pos, void *dst, size_t bytes) {
    const struct kosdec_afs_member *m = user;
    size_t used;
    if(pos > m->bytes || bytes > m->bytes - pos)
        return -1;
    return kosdec_afs_read(m, pos, dst, bytes, &used) != KOSDEC_AFS_OK ||
           used != bytes ? -1 : 0;
}

int kosdec_tm2x_open_afs(kosdec_tm2x_avi_t *avi, struct kosdec_afs_member *m) {
    return m ? kosdec_tm2x_open(avi, member_read, m, m->bytes) : -1;
}
