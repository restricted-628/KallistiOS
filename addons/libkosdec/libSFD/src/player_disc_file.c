/* Copyright (C) 2026 Joseph Black */

#include <kosdec/sfd_disc_file.h>
#include "player_disc_internal.h"
#include <dc/fs_iso9660.h>
#include <errno.h>
#include <fcntl.h>
#include <stdalign.h>
#include <string.h>

enum { SECTOR = 2048, MAX_STAGING = 32768 };

struct kosdec_sfd_disc_file {
    file_t fd;
    cdrom_request_t *request;
    uint8_t *staging;
    size_t capacity, cursor, available, requested;
    uint32_t remaining, timeout;
    bool cancel_requested, owned, exact_tail, vfs;
};

size_t kosdec_sfd_disc_file_workspace_size(void) {
    return sizeof(struct kosdec_sfd_disc_file);
}

size_t kosdec_sfd_disc_file_workspace_alignment(void) {
    return alignof(struct kosdec_sfd_disc_file);
}

struct kosdec_sfd_disc_file *kosdec_sfd_disc_file_init(void *workspace, size_t bytes,
    void *staging, size_t capacity, uint32_t timeout) {
    if(!workspace || bytes < sizeof(struct kosdec_sfd_disc_file) ||
       (uintptr_t)workspace % alignof(struct kosdec_sfd_disc_file) ||
       !staging || ((uintptr_t)staging & 31u) || capacity < SECTOR ||
       capacity > MAX_STAGING || capacity % SECTOR || !timeout)
        return NULL;
    struct kosdec_sfd_disc_file *file = workspace;
    *file = (struct kosdec_sfd_disc_file) {
        .fd = FILEHND_INVALID, .staging = staging, .capacity = capacity, .timeout = timeout
    };
    return file;
}

/* Remaining work is a distinct result from a terminal driver errno. */
static int transfer_error(int error) {
    return error > 0 && error != EAGAIN ? error : EIO;
}

static int retire(struct kosdec_sfd_disc_file *file, cdrom_request_status_t *status) {
    if(cdrom_request_get_status(file->request, status) < 0)
        return transfer_error(errno);
    if(status->state == CDROM_REQUEST_QUEUED || status->state == CDROM_REQUEST_RUNNING)
        return EAGAIN;
    if(cdrom_request_destroy(file->request) < 0)
        return errno == EBUSY ? EAGAIN : transfer_error(errno);
    file->request = NULL;
    file->cancel_requested = false;
    return 0;
}

static int read_file(void *context, uint8_t *out, size_t room, size_t *bytes, bool *eof) {
    struct kosdec_sfd_disc_file *file = context;
    if(file->request) {
        cdrom_request_status_t status;
        int error = retire(file, &status);
        if(error)
            return error;
        size_t expected = file->remaining < file->requested ? file->remaining : file->requested;
        size_t physical = (expected + SECTOR - 1) / SECTOR * SECTOR;
        if(status.state != CDROM_REQUEST_COMPLETE || status.backend != CDROM_REQUEST_BACKEND_DIRECT ||
           status.error || status.requested_bytes != file->requested || status.data_bytes != expected ||
           status.completed_bytes != expected || status.io_bytes != physical ||
           status.io_completed_bytes != physical)
            return transfer_error(status.error);
        file->remaining -= expected;
        file->cursor = 0;
        file->available = expected;
        return 0;
    }
    if(file->available) {
        *bytes = room < file->available ? room : file->available;
        memcpy(out, file->staging + file->cursor, *bytes);
        file->cursor += *bytes;
        file->available -= *bytes;
    } else if(file->remaining) {
        size_t wanted = file->remaining < file->capacity ? file->remaining : file->capacity;
        if(file->vfs) {
            ssize_t received = fs_read(file->fd, file->staging, wanted);
            if(received < 0)
                return errno == EAGAIN ? EAGAIN : transfer_error(errno);
            if(!received || (size_t)received > wanted)
                return EIO;
            file->remaining -= (size_t)received;
            file->cursor = 0;
            file->available = (size_t)received;
            return 0;
        }
        if(file->exact_tail && wanted % SECTOR) {
            file->requested = wanted;
            file->request = fs_iso9660_read_async(file->fd, file->staging, wanted,
                file->timeout, NULL, NULL);
        } else {
            size_t sectors = (wanted + SECTOR - 1) / SECTOR;
            file->requested = sectors * SECTOR;
            file->request = fs_iso9660_read_direct_async(file->fd, file->staging, sectors,
                file->timeout, NULL, NULL);
        }
        if(!file->request)
            return errno == EAGAIN || errno == EBUSY ? EAGAIN : transfer_error(errno);
    }
    *eof = !file->remaining && !file->available;
    return 0;
}

static int close_file(void *context) {
    struct kosdec_sfd_disc_file *file = context;
    if(file->request) {
        if(!file->cancel_requested) {
            if(cdrom_request_cancel(file->request) < 0)
                return transfer_error(errno);
            file->cancel_requested = true;
        }
        cdrom_request_status_t status;
        int error = retire(file, &status);
        if(error)
            return error;
    }
    if(file->fd != FILEHND_INVALID) {
        if(file->owned && fs_close(file->fd) < 0)
            return transfer_error(errno);
        file->fd = FILEHND_INVALID;
    }
    return 0;
}

const struct kosdec_sfd_file_ops kosdec_sfd_private_disc_ops = {
    .read = read_file, .close = close_file
};

bool kosdec_sfd_private_disc_idle(const struct kosdec_sfd_disc_file *file) {
    return file && file->fd == FILEHND_INVALID;
}

bool kosdec_sfd_private_disc_read_end(const struct kosdec_sfd_disc_file *file) {
    return !file->remaining && !file->request;
}

void kosdec_sfd_private_disc_attach(struct kosdec_sfd_disc_file *file, file_t fd,
    uint32_t size, bool owned) {
    file->fd = fd;
    file->remaining = size;
    file->owned = owned;
    file->exact_tail = file->vfs = false;
    file->cursor = file->available = 0;
}

/* The descriptor is already positioned at a sector-aligned region. */
void kosdec_sfd_private_disc_attach_range(struct kosdec_sfd_disc_file *file,
    file_t fd, uint32_t bytes) {
    kosdec_sfd_private_disc_attach(file, fd, bytes, false);
    file->exact_tail = true;
}

void kosdec_sfd_private_disc_attach_vfs(struct kosdec_sfd_disc_file *file,
    file_t fd, uint32_t bytes) {
    kosdec_sfd_private_disc_attach(file, fd, bytes, false);
    file->vfs = true;
}

int kosdec_sfd_private_disc_prefetch(struct kosdec_sfd_disc_file *file) {
    if(file->available)
        return 0;
    size_t bytes = 0;
    bool eof = false;
    return read_file(file, NULL, 0, &bytes, &eof);
}

int kosdec_sfd_private_disc_open(const char *path, file_t *out, uint32_t *bytes) {
    if(fs_iso9660_get_backend() != FS_ISO9660_BACKEND_DIRECT)
        return ENOTSUP;
    file_t fd = fs_open(path, O_RDONLY);
    if(fd == FILEHND_INVALID)
        return errno ? errno : EIO;
    iso9660_file_info_t info;
    int error = 0;
    if(fs_iso9660_get_file_info(fd, &info) < 0)
        error = errno ? errno : EIO;
    else if(info.flags & ISO9660_FILE_DIRECTORY)
        error = EISDIR;
    else if(fs_iso9660_get_backend() != FS_ISO9660_BACKEND_DIRECT ||
            (info.flags & ISO9660_FILE_MULTI_EXTENT) || info.file_unit_size || info.interleave_gap)
        error = ENOTSUP;
    else if(!info.size)
        error = ENODATA;
    if(error) {
        (void)fs_close(fd);
        return error;
    }
    *out = fd;
    *bytes = info.size;
    return 0;
}

enum kosdec_sfd_player_result kosdec_sfd_player_start_disc_file(
    struct kosdec_sfd_player *player, struct kosdec_sfd_disc_file *file, const char *path) {
    if(!file)
        return KOSDEC_SFD_PLAYER_INVALID;
    enum kosdec_sfd_player_result ready = kosdec_sfd_private_file_ready(player, path);
    if(ready != KOSDEC_SFD_PLAYER_OK)
        return ready;
    if(!kosdec_sfd_private_disc_idle(file))
        return KOSDEC_SFD_PLAYER_BUSY;
    file_t fd;
    uint32_t size;
    int error = kosdec_sfd_private_disc_open(path, &fd, &size);
    if(error) {
        errno = error;
        return KOSDEC_SFD_PLAYER_ERROR;
    }

    enum kosdec_sfd_player_result result =
        kosdec_sfd_private_start_file(player, file, &kosdec_sfd_private_disc_ops);
    if(result != KOSDEC_SFD_PLAYER_OK) {
        error = errno;
        (void)fs_close(fd);
        errno = error;
        return result;
    }
    kosdec_sfd_private_disc_attach(file, fd, size, true);
    return result;
}
