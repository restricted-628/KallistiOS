/* Copyright (C) 2026 Joseph Black */
#include <kosdec/tm2x_disc.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

enum { SECTOR = 2048, BATCH = 16 * SECTOR };

int kosdec_tm2x_disc_init(kosdec_tm2x_disc_t *d, file_t fd,
                          void *cache, size_t capacity) {
    if(!d || !cache || (uintptr_t)cache % 32 || !capacity || capacity % SECTOR) {
        errno = EINVAL;
        return -1;
    }
    iso9660_file_info_t info;
    if(fs_iso9660_get_file_info(fd, &info) < 0)
        return -1;
    if(fs_iso9660_get_backend() != FS_ISO9660_BACKEND_DIRECT ||
       (info.flags & (ISO9660_FILE_DIRECTORY | ISO9660_FILE_MULTI_EXTENT)) ||
       info.file_unit_size || info.interleave_gap) {
        errno = ENOTSUP;
        return -1;
    }
    *d = (kosdec_tm2x_disc_t){
        .fd = fd, .bytes = info.size, .cache = cache, .capacity = capacity,
        .length = info.size
    };
    return 0;
}

static int seek_sector(kosdec_tm2x_disc_t *d, uint32_t base) {
    /* The aligned position fits a signed seek from either end. */
    off_t at = base <= INT32_MAX ? fs_seek(d->fd, (off_t)base, SEEK_SET) :
               fs_seek(d->fd, -(off_t)(d->bytes - base), SEEK_END);
    if(at == (off_t)-1)
        return -1;
    if((uint32_t)at == base)
        return 0;
    errno = EIO;
    return -1;
}

/* Retain the span between audio and video cursors. Fill small forward
   gaps sequentially; a distant seek or rewind restarts at the new sector.
   Bound each blocking command independently of the history capacity. */
static int window(kosdec_tm2x_disc_t *d, uint32_t pos) {
    size_t gap = d->capacity < BATCH ? d->capacity : BATCH;
    if(pos < d->first || (pos > d->end && pos - d->end >= gap))
        d->first = d->end = pos - pos % SECTOR;
    while(pos >= d->end) {
        uint32_t base = d->end;
        if(base == d->first && seek_sector(d, base))
            return -1;
        size_t slot = base % d->capacity;
        size_t want = d->capacity - slot;
        if(want > BATCH)
            want = BATCH;
        if(want > d->bytes - base)
            want = d->bytes - base;
        ssize_t got = fs_iso9660_read_direct(d->fd, d->cache + slot,
                                             (want + SECTOR - 1) / SECTOR);
        if(got < 0 || (size_t)got != want) {
            /* A partial transfer may already have overwritten history. */
            d->first = d->end = base;
            if(got >= 0)
                errno = EIO;
            return -1;
        }
        d->end += want;
        /* EOF padding also overwrites bytes at the start of the ring. */
        uint32_t padding = (SECTOR - want % SECTOR) % SECTOR;
        if(d->end - d->first > d->capacity - padding)
            d->first = d->end - (d->capacity - padding);
    }
    return 0;
}

ptrdiff_t kosdec_tm2x_disc_read_at(void *context, uint64_t offset,
                                  void *dst, size_t bytes) {
    kosdec_tm2x_disc_t *d = context;
    if(d && (d->timeout || d->closing)) {
        errno = EBUSY;
        return -1;
    }
    if(!d || !d->capacity || (!dst && bytes)) {
        errno = EINVAL;
        return -1;
    }
    if(offset >= d->bytes)
        return 0;
    uint32_t pos = offset;
    if(bytes > d->bytes - pos)
        bytes = d->bytes - pos;
    if(bytes > PTRDIFF_MAX)
        bytes = PTRDIFF_MAX;
    size_t done = 0;
    while(done < bytes) {
        if(window(d, pos))
            return -1;
        size_t slot = pos % d->capacity;
        size_t n = d->end - pos;
        if(n > d->capacity - slot)
            n = d->capacity - slot;
        if(n > bytes - done)
            n = bytes - done;
        memcpy((uint8_t *)dst + done, d->cache + slot, n);
        pos += n;
        done += n;
    }
    return done;
}

static int exact(void *user, uint32_t pos, void *dst, size_t n) {
    kosdec_tm2x_disc_t *d = user;
    if(pos > d->length || n > d->length - pos)
        return -1;
    pos += d->offset;
    while(n) {
        ptrdiff_t got = kosdec_tm2x_disc_read_at(d, pos, dst, n);
        if(got <= 0)
            return -1;
        dst = (uint8_t *)dst + got;
        pos += got;
        n -= got;
    }
    return 0;
}

int kosdec_tm2x_open_disc(kosdec_tm2x_avi_t *movie, kosdec_tm2x_disc_t *disc) {
    if(!disc || disc->timeout || disc->closing)
        return -1;
    disc->offset = 0;
    disc->length = disc->bytes;
    return kosdec_tm2x_open(movie, exact, disc, disc->bytes);
}

/* Submission owns the entire physical destination, including EOF padding.
   Publish only after backend, status, byte counts and retirement agree. */
static int retire(kosdec_tm2x_disc_t *d) {
    cdrom_request_status_t s;
    if(cdrom_request_get_status(d->request, &s) < 0)
        return -1;
    if(s.state == CDROM_REQUEST_QUEUED || s.state == CDROM_REQUEST_RUNNING)
        return 1;
    if(cdrom_request_destroy(d->request) < 0)
        return errno == EBUSY ? 1 : -1;
    d->request = NULL;
    if(d->closing)
        return 0;
    size_t data = d->bytes - d->end;
    if(data > d->pending)
        data = d->pending;
    if(s.state != CDROM_REQUEST_COMPLETE || s.backend != CDROM_REQUEST_BACKEND_DIRECT ||
       s.error || s.requested_bytes != d->pending || s.io_bytes != d->pending ||
       s.io_completed_bytes != d->pending || s.data_bytes != data || s.completed_bytes != data) {
        errno = s.error > 0 ? s.error : EIO;
        return -1;
    }
    d->end += data;
    return 0;
}

static int submit(kosdec_tm2x_disc_t *d, uint32_t pos) {
    size_t gap = d->capacity < BATCH ? d->capacity : BATCH;
    if(pos < d->first || (pos > d->end && pos - d->end >= gap))
        d->first = d->end = pos - pos % SECTOR;
    if(d->first == d->end && seek_sector(d, d->end))
        return -1;
    size_t slot = d->end % d->capacity;
    size_t n = d->capacity - slot;
    if(n > BATCH)
        n = BATCH;
    uint32_t left = d->offset + d->length - d->end;
    if(n > left)
        n = (left + SECTOR - 1) / SECTOR * SECTOR;
    d->request = fs_iso9660_read_direct_async(d->fd, d->cache + slot,
                                              n / SECTOR, d->timeout, NULL, NULL);
    if(!d->request)
        return errno == EAGAIN || errno == EBUSY ? 0 : -1;
    d->pending = n;
    if(d->end - d->first > d->capacity - n)
        d->first = d->end - (d->capacity - n);
    return 0;
}

static ptrdiff_t pull(void *context, uint32_t pos, void *dst, size_t n) {
    kosdec_tm2x_disc_t *d = context;
    if(d->closing || d->fault || pos > d->length || n > d->length - pos)
        return -1;
    pos += d->offset;
    if(d->request && retire(d) < 0)
        goto failed;
    /* Either cursor may retire a request. Even a one-sector cache must
       let the requesting cursor consume the result before eviction. */
    if(pos < d->first || pos >= d->end) {
        if(d->waiting && d->wanted != pos)
            return 0;
        d->waiting = 1;
        d->wanted = pos;
        if(!d->request && submit(d, pos))
            goto failed;
        return 0;
    }
    if(d->waiting && d->wanted == pos)
        d->waiting = 0;
    size_t slot = pos % d->capacity;
    if(n > d->end - pos)
        n = d->end - pos;
    if(n > d->capacity - slot)
        n = d->capacity - slot;
    memcpy(dst, d->cache + slot, n);
    return n;
failed:
    d->fault = errno ? errno : EIO;
    return -1;
}

/* Run even on presentation-only turns. Fill ahead of a burst without
   displacing either cursor's next byte. Demand reads take priority. */
static int prefetch(void *context, uint32_t keep) {
    kosdec_tm2x_disc_t *d = context;
    if(d->closing || d->fault || keep > d->length)
        return -1;
    if(d->request && retire(d) < 0)
        goto failed;
    keep += d->offset;
    if(!d->request && !d->waiting && d->capacity > BATCH &&
       d->end < d->offset + d->length && d->first <= keep && keep <= d->end &&
       d->end - keep <= d->capacity - BATCH && submit(d, d->end))
        goto failed;
    return 0;
failed:
    d->fault = errno ? errno : EIO;
    return -1;
}

int kosdec_tm2x_open_disc_async(kosdec_tm2x_avi_t *movie, kosdec_tm2x_disc_t *d,
                                uint32_t offset, uint32_t bytes, uint32_t timeout) {
    if(!d || !d->capacity || d->closing || d->timeout || !timeout ||
       offset > d->bytes || bytes > d->bytes - offset)
        return -1;
    d->offset = offset;
    d->length = bytes;
    if(kosdec_tm2x_open(movie, exact, d, bytes))
        return -1;
    d->timeout = timeout;
    movie->pull = pull;
    movie->prefetch = prefetch;
    return 0;
}

int kosdec_tm2x_disc_close(kosdec_tm2x_disc_t *d) {
    if(!d)
        return -1;
    d->closing = 1;
    if(!d->request)
        return 0;
    if(!d->cancelled) {
        if(cdrom_request_cancel(d->request) < 0)
            return -1;
        d->cancelled = 1;
    }
    return retire(d);
}
