/* KOS Video direct ISO reader. Aligned commands only, one writer. */
#include "disc.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>

enum { SECTOR = 2048, BATCH = 16*SECTOR };

int kvx_disc_init(kvx_disc *d, file_t fd, void *cache, size_t capacity) {
    if(!d || !cache || (uintptr_t)cache%32 || capacity < BATCH || capacity%BATCH)
        return -1;
    iso9660_file_info_t info;
    if(fs_iso9660_get_file_info(fd,&info) < 0 || !info.size ||
       fs_iso9660_get_backend()!=FS_ISO9660_BACKEND_DIRECT ||
       (info.flags & (ISO9660_FILE_DIRECTORY|ISO9660_FILE_MULTI_EXTENT)) ||
       info.file_unit_size || info.interleave_gap || fs_seek(fd,0,SEEK_SET)!=0)
        return -1;
    *d=(kvx_disc){.fd=fd,.cache=cache,.capacity=capacity,.bytes=info.size};
    return 0;
}

int kvx_disc_retire(kvx_disc *d) {
    cdrom_request_status_t s;
    if(cdrom_request_get_status(d->request,&s)<0) return -1;
    if(s.state==CDROM_REQUEST_QUEUED || s.state==CDROM_REQUEST_RUNNING) return 1;
    if(cdrom_request_destroy(d->request)<0) return errno==EBUSY ? 1 : -1;
    d->request=NULL;
    if(d->closing) return 0;
    size_t data=d->bytes-d->end;
    if(data>d->pending) data=d->pending;
    if(s.state!=CDROM_REQUEST_COMPLETE || s.backend!=CDROM_REQUEST_BACKEND_DIRECT ||
       s.error || s.requested_bytes!=d->pending || s.io_bytes!=d->pending ||
       s.io_completed_bytes!=d->pending || s.data_bytes!=data || s.completed_bytes!=data)
        return -1;
    d->end+=data;
    return 0;
}

int kvx_prefetch(kvx_disc *d, uint32_t consumed) {
    if(d->closing || consumed>d->end || d->end-consumed>d->capacity) return -1;
    if(d->request && kvx_disc_retire(d)<0) return -1;
    if(d->request || d->end==d->bytes || d->end-consumed>d->capacity-BATCH)
        return 0;
    size_t left=d->bytes-d->end;
    size_t n=left<BATCH ? (left+SECTOR-1)/SECTOR*SECTOR : BATCH;
    /* end advances in whole batches except at EOF. No command wraps. */
    d->request=fs_iso9660_read_direct_async(d->fd,d->cache+d->end%d->capacity,
                                            n/SECTOR,4000,NULL,NULL);
    if(!d->request)
        return errno==EAGAIN || errno==EBUSY ? 0 : -1;
    d->pending=n;
    return 0;
}

ptrdiff_t kvx_pull_bytes(void *user, uint32_t pos, void *dst, size_t n) {
    kvx_disc *d=user;
    if(pos>d->bytes || n>d->bytes-pos || kvx_prefetch(d,pos)) return -1;
    size_t slot=pos%d->capacity;
    if(n>d->end-pos) n=d->end-pos;
    if(n>d->capacity-slot) n=d->capacity-slot;
    memcpy(dst,d->cache+slot,n);
    return n;
}

int kvx_disc_close(kvx_disc *d) {
    if(!d || d->bound) return -1;
    d->closing=1;
    if(!d->request) return 0;
    if(!d->cancelled) {
        if(cdrom_request_cancel(d->request)<0) return -1;
        d->cancelled=1;
    }
    return kvx_disc_retire(d);
}
