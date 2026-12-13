/* Host-only direct ISO transport signatures. */
#ifndef TM2X_TEST_ISO_H
#define TM2X_TEST_ISO_H
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>
typedef int file_t;
typedef enum { FS_ISO9660_BACKEND_BIOS, FS_ISO9660_BACKEND_DIRECT } fs_iso9660_backend_t;
enum { ISO9660_FILE_DIRECTORY = 2, ISO9660_FILE_MULTI_EXTENT = 128 };
typedef struct {
    uint32_t size;
    uint8_t flags, file_unit_size, interleave_gap;
} iso9660_file_info_t;
fs_iso9660_backend_t fs_iso9660_get_backend(void);
int fs_iso9660_get_file_info(file_t fd, iso9660_file_info_t *info);
off_t fs_seek(file_t fd, off_t offset, int whence);
ssize_t fs_iso9660_read_direct(file_t fd, void *dst, size_t sectors);
typedef struct cdrom_request cdrom_request_t;
enum { CDROM_REQUEST_QUEUED, CDROM_REQUEST_RUNNING, CDROM_REQUEST_COMPLETE,
       CDROM_REQUEST_CANCELLED, CDROM_REQUEST_TIMED_OUT };
enum { CDROM_REQUEST_BACKEND_DIRECT = 1 };
typedef struct {
    int state, backend, error;
    size_t requested_bytes, data_bytes, completed_bytes, io_bytes, io_completed_bytes;
} cdrom_request_status_t;
typedef void (*cdrom_request_callback_t)(cdrom_request_t *, const cdrom_request_status_t *, void *);
cdrom_request_t *fs_iso9660_read_direct_async(file_t fd, void *dst, size_t count,
    uint32_t timeout, cdrom_request_callback_t callback, void *context);
int cdrom_request_get_status(cdrom_request_t *r, cdrom_request_status_t *s);
int cdrom_request_destroy(cdrom_request_t *r);
int cdrom_request_cancel(cdrom_request_t *r);
#endif
