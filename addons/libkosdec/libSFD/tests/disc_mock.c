#include "disc_mock.h"
#include <dc/fs_iso9660.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

enum { SECTOR = 2048, FILES = 20 };
static struct descriptor {
    const uint8_t *source;
    size_t cursor, length;
    bool used;
} files[FILES];
static struct cdrom_request {
    int fd;
    uint8_t *buffer;
    size_t length, requested, rounded;
    unsigned waits;
    bool active, cancelled, terminal, had_busy;
} request;

struct sfd_disc_mock disc_mock;

int fs_open(const char *path, int mode) {
    (void)mode;
    const uint8_t *source;
    size_t length;
    if(!strcmp(path, disc_mock.path)) {
        source = disc_mock.source;
        length = disc_mock.length;
    } else if(disc_mock.path_b && !strcmp(path, disc_mock.path_b)) {
        source = disc_mock.source_b;
        length = disc_mock.length_b;
    } else {
        errno = ENOENT;
        return -1;
    }
    for(int i = 0; i < FILES; ++i) {
        if(!files[i].used) {
            files[i] = (struct descriptor){.used = true, .source = source, .length = length};
            ++disc_mock.opens;
            return i;
        }
    }
    errno = EMFILE;
    return -1;
}

int fs_close(file_t fd) {
    assert(fd >= 0 && fd < FILES && files[fd].used);
    assert(!request.active || request.fd != fd);
    files[fd].used = false;
    ++disc_mock.closes;
    return 0;
}

int64_t fs_total64(file_t fd) {
    assert(fd >= 0 && fd < FILES && files[fd].used);
    return files[fd].length;
}

int64_t fs_seek64(file_t fd, int64_t offset, int whence) {
    assert(fd >= 0 && fd < FILES && files[fd].used);
    assert(!request.active || request.fd != fd);
    assert(whence == SEEK_SET && offset >= 0 && (uint64_t)offset <= files[fd].length);
    files[fd].cursor = offset;
    return offset;
}

static void check_bounds(file_t fd, size_t requested) {
    bool second = files[fd].source == disc_mock.source_b;
    size_t span = second ? disc_mock.span_b : disc_mock.span;
    size_t start = second ? disc_mock.start_b : disc_mock.start;
    if(span) {
        assert(files[fd].cursor >= start && files[fd].cursor <= start + span);
        assert(requested <= start + span - files[fd].cursor);
    }
}

ssize_t fs_read(file_t fd, void *buffer, size_t bytes) {
    assert(fd >= 0 && fd < FILES && files[fd].used);
    assert(!request.active || request.fd != fd);
    check_bounds(fd, bytes);
    size_t left = files[fd].length - files[fd].cursor;
    if(bytes > left)
        bytes = left;
    if(bytes > 3)
        bytes = 3;
    memcpy(buffer, files[fd].source + files[fd].cursor, bytes);
    files[fd].cursor += bytes;
    return bytes;
}

fs_iso9660_backend_t fs_iso9660_get_backend(void) {
    return disc_mock.bios ? FS_ISO9660_BACKEND_BIOS : FS_ISO9660_BACKEND_DIRECT;
}

int fs_iso9660_get_file_info(file_t fd, iso9660_file_info_t *info) {
    assert(fd >= 0 && fd < FILES && files[fd].used);
    *info = (iso9660_file_info_t){.size = files[fd].length};
    return 0;
}

static cdrom_request_t *submit(file_t fd, void *buffer, size_t requested, uint32_t timeout,
    cdrom_request_callback_t callback, void *data) {
    assert(fd >= 0 && fd < FILES && files[fd].used && !request.active);
    assert(!callback && !data && timeout && requested && !((uintptr_t)buffer & 31));
    assert(!(files[fd].cursor % SECTOR));
    check_bounds(fd, requested);
    size_t left = files[fd].length - files[fd].cursor;
    size_t length = left < requested ? left : requested;
    assert(length);
    size_t rounded = (length + SECTOR - 1) / SECTOR * SECTOR;
    request = (struct cdrom_request) {
        .fd = fd, .buffer = buffer, .length = length, .requested = requested, .rounded = rounded,
        .waits = 2, .active = true
    };
    memset(buffer, 0x56, rounded);
    ++disc_mock.submits;
    return &request;
}

cdrom_request_t *fs_iso9660_read_direct_async(file_t fd, void *buffer, size_t sectors,
    uint32_t timeout, cdrom_request_callback_t callback, void *data) {
    return submit(fd, buffer, sectors * SECTOR, timeout, callback, data);
}

cdrom_request_t *fs_iso9660_read_async(file_t fd, void *buffer, size_t bytes,
    uint32_t timeout, cdrom_request_callback_t callback, void *data) {
    assert(bytes % SECTOR);
    ++disc_mock.byte_reads;
    return submit(fd, buffer, bytes, timeout, callback, data);
}

int cdrom_request_get_status(const cdrom_request_t *handle, cdrom_request_status_t *status) {
    assert(handle == &request && request.active);
    ++disc_mock.polls;
    *status = (cdrom_request_status_t) {
        .backend = disc_mock.wrong_backend ? CDROM_REQUEST_BACKEND_BIOS : CDROM_REQUEST_BACKEND_DIRECT,
        .requested_bytes = request.requested, .data_bytes = request.length, .io_bytes = request.rounded
    };
    if(request.waits) {
        --request.waits;
        status->state = CDROM_REQUEST_RUNNING;
        return 0;
    }
    int error = files[request.fd].source == disc_mock.source_b && disc_mock.read_error_b ?
        disc_mock.read_error_b : disc_mock.read_error;
    status->state = request.cancelled ? CDROM_REQUEST_CANCELLED :
        error ? CDROM_REQUEST_ERROR : CDROM_REQUEST_COMPLETE;
    status->error = request.cancelled ? ECANCELED : error;
    if(status->state == CDROM_REQUEST_COMPLETE) {
        status->io_completed_bytes = request.rounded;
        status->completed_bytes = request.length;
        if(!request.terminal) {
            memcpy(request.buffer, files[request.fd].source + files[request.fd].cursor, request.length);
            files[request.fd].cursor += request.length;
        }
    }
    request.terminal = true;
    return 0;
}

int cdrom_request_cancel(cdrom_request_t *handle) {
    assert(handle == &request && request.active && !request.cancelled);
    request.cancelled = true;
    ++disc_mock.cancels;
    return 0;
}

int cdrom_request_destroy(cdrom_request_t *handle) {
    assert(handle == &request && request.active && request.terminal);
    if(!request.had_busy) {
        request.had_busy = true;
        ++disc_mock.busy_destroys;
        errno = EBUSY;
        return -1;
    }
    request.active = false;
    ++disc_mock.destroys;
    return 0;
}
