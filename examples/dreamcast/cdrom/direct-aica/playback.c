/* Play generated PCM and native ADPCM AFS members without a RAM audio buffer. */
#include <kos.h>
#include <stdlib.h>
#include <kosdec/afs_gdstream.h>

#define ARCHIVE "/cd/tones.afs"

static ptrdiff_t read_at(void *context, uint64_t offset, void *buffer, size_t bytes) {
    file_t fd = *(file_t *)context;
    if(fs_seek(fd, (off_t)offset, SEEK_SET) < 0)
        return -1;
    return fs_read(fd, buffer, bytes);
}

static int exercise(struct kosdec_afs *archive, unsigned id,
                    const snd_gdstream_config_t *config) {
    struct kosdec_afs_member member;
    snd_gdstream_status_t status = {0};
    if(kosdec_afs_get(archive, id, &member) != KOSDEC_AFS_OK)
        return -1;
    snd_gdstream_t *player = kosdec_afs_gdstream_open(ARCHIVE, &member, config);
    if(!player)
        return -1;

    uint64_t end = timer_ms_gettime64() + 12000;
    unsigned movement = 0, last = 0;
    do {
        thd_sleep(25);
        snd_gdstream_get_status(player, &status);
        if(status.error)
            break;
        if(status.playing && status.position != last)
            ++movement;
        last = status.position;
    } while(status.banks < 10 && timer_ms_gettime64() < end);

    printf("GDAUDIO %u banks=%lu wraps=%lu changes=%u recoveries=%u error=%d\n",
           id, (unsigned long)status.banks, (unsigned long)status.wraps,
           movement, status.recoveries, status.error);
    if(snd_gdstream_close(player) < 0)
        abort();
    return status.playing && !status.error && !status.recoveries &&
           status.wraps >= 2 && movement > 10 ? 0 : -1;
}

int main(void) {
    const snd_gdstream_config_t configs[] = {
        { SND_STREAM_FORMAT_PCM16, 44100, 2, 16 },
        { SND_STREAM_FORMAT_PCM8, 44100, 1, 8 },
        { SND_STREAM_FORMAT_ADPCM, 44100, 1, 4 },
    };
    struct kosdec_afs archive;
    file_t fd = fs_open(ARCHIVE, O_RDONLY);
    if(fd == FILEHND_INVALID ||
       kosdec_afs_open(&archive, read_at, &fd, fs_total(fd)) != KOSDEC_AFS_OK ||
       snd_stream_init() < 0) {
        printf("GDAUDIO FAIL init errno=%d\n", errno);
        return 1;
    }
    int failed = 0;
    for(unsigned i = 0; i < 3; ++i) {
        if(exercise(&archive, i, &configs[i]) < 0)
            failed = 1;
    }
    fs_close(fd);
    snd_stream_shutdown();
    puts(failed ? "GDAUDIO FAIL" : "GDAUDIO PASS");
    return failed;
}
