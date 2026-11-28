/* Host signatures for exercising the adapter with controlled completions. */
#ifndef SFD_TEST_ISO9660_H
#define SFD_TEST_ISO9660_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

typedef int file_t;
#define FILEHND_INVALID (-1)
#define ISO9660_FILE_DIRECTORY 0x02u
#define ISO9660_FILE_MULTI_EXTENT 0x80u

typedef enum fs_iso9660_backend {
    FS_ISO9660_BACKEND_BIOS, FS_ISO9660_BACKEND_DIRECT
} fs_iso9660_backend_t;

typedef struct iso9660_file_info {
    uint32_t extent_lba, extent_fad, size, sector_count;
    uint8_t flags, ext_attr_length, file_unit_size, interleave_gap;
} iso9660_file_info_t;

typedef struct cdrom_request cdrom_request_t;
typedef enum cdrom_request_state {
    CDROM_REQUEST_QUEUED, CDROM_REQUEST_RUNNING, CDROM_REQUEST_COMPLETE,
    CDROM_REQUEST_CANCELLED, CDROM_REQUEST_ERROR, CDROM_REQUEST_TIMED_OUT
} cdrom_request_state_t;
typedef enum cdrom_request_backend {
    CDROM_REQUEST_BACKEND_BIOS, CDROM_REQUEST_BACKEND_DIRECT
} cdrom_request_backend_t;
typedef struct cdrom_request_status {
    cdrom_request_backend_t backend;
    cdrom_request_state_t state;
    int error;
    size_t requested_bytes, data_bytes, completed_bytes, io_bytes, io_completed_bytes;
} cdrom_request_status_t;
typedef void (*cdrom_request_callback_t)(cdrom_request_t *, const cdrom_request_status_t *, void *);

int fs_open(const char *path, int mode);
int fs_close(file_t fd);
int64_t fs_total64(file_t fd);
int64_t fs_seek64(file_t fd, int64_t offset, int whence);
ssize_t fs_read(file_t fd, void *buffer, size_t bytes);
fs_iso9660_backend_t fs_iso9660_get_backend(void);
int fs_iso9660_get_file_info(file_t fd, iso9660_file_info_t *info);
cdrom_request_t *fs_iso9660_read_direct_async(file_t fd, void *buffer, size_t sectors,
    uint32_t timeout, cdrom_request_callback_t callback, void *data);
cdrom_request_t *fs_iso9660_read_async(file_t fd, void *buffer, size_t bytes,
    uint32_t timeout, cdrom_request_callback_t callback, void *data);
int cdrom_request_get_status(const cdrom_request_t *request, cdrom_request_status_t *status);
int cdrom_request_cancel(cdrom_request_t *request);
int cdrom_request_destroy(cdrom_request_t *request);
#endif
