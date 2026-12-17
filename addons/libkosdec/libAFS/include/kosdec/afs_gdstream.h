/* Direct AICA playback of an aligned libAFS member on an ISO9660 disc. */
#ifndef KOSDEC_AFS_GDSTREAM_H
#define KOSDEC_AFS_GDSTREAM_H

#include <kosdec/afs.h>
#include <dc/sound/gdstream.h>
#include <errno.h>

/* Use the exact member length. Rounded partition sectors can include padding
   or bytes from another member. The path must name the same archive. */
static inline snd_gdstream_t *kosdec_afs_gdstream_open(
        const char *path, const struct kosdec_afs_member *member,
        const snd_gdstream_config_t *config) {
    if(!member || !member->archive || member->id >= member->archive->count ||
       member->offset > member->archive->bytes ||
       member->bytes > member->archive->bytes - member->offset) {
        errno = EINVAL;
        return NULL;
    }
    return snd_gdstream_open(path, member->offset, member->bytes, config);
}
#endif
