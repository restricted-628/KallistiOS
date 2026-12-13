/* Copyright (C) 2026 Joseph Black */
#include <kos.h>
#include <kosdec/tm2x_player.h>
#include <kosdec/tm2x_disc.h>
#include <malloc.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

enum { CACHE_BYTES = 384 * 1024 };

#ifdef TM2X_AFS
#include <kosdec/tm2x_afs.h>
#include <limits.h>
static ptrdiff_t read_at(void *context, uint64_t offset, void *data, size_t bytes) {
    FILE *file = context;
    if(offset > LONG_MAX || fseek(file, (long)offset, SEEK_SET))
        return -1;
    size_t n = fread(data, 1, bytes, file);
    return ferror(file) ? -1 : (ptrdiff_t)n;
}
#else
static int read_at(void *file, uint32_t offset, void *data, size_t bytes) {
    return fseek(file, (long)offset, SEEK_SET) || fread(data, 1, bytes, file) != bytes;
}
#endif

int main(int argc, char **argv) {
    int vfs = argc > 1 && !strcmp(argv[1], "--vfs");
    int arg = vfs ? 2 : 1;
#ifdef TM2X_AFS
    const char *path = argc > arg ? argv[arg] : "/cd/MOVIES.AFS";
    struct kosdec_afs archive;
    struct kosdec_afs_member member;
#else
    const char *path = argc > arg ? argv[arg] : "/cd/MOVIE.AVI";
#endif
    FILE *file = NULL;
    file_t fd = FILEHND_INVALID;
    void *cache = NULL;
    kosdec_tm2x_disc_t disc = {0};
    int result = 1;
    kosdec_tm2x_avi_t movie;
    if(!vfs && !strncmp(path, "/cd/", 4)) {
        fd = fs_open(path, O_RDONLY);
        if(fd == FILEHND_INVALID)
            goto done;
        cache = memalign(32, CACHE_BYTES);
        if(!cache || kosdec_tm2x_disc_init(&disc, fd, cache, CACHE_BYTES))
            goto done;
#ifdef TM2X_AFS
        if(kosdec_afs_open(&archive, kosdec_tm2x_disc_read_at, &disc, disc.bytes))
            goto done;
#else
        if(kosdec_tm2x_open_disc_async(&movie, &disc, 0, disc.bytes, 4000))
            goto done;
#endif
    }
    else {
        file = fopen(path, "rb");
        if(!file || fseek(file, 0, SEEK_END))
            goto done;
        long size = ftell(file);
#ifdef TM2X_AFS
        if(size <= 0 || kosdec_afs_open(&archive, read_at, file, size))
            goto done;
#else
        if(size <= 0 || kosdec_tm2x_open(&movie, read_at, file, size))
            goto done;
#endif
    }
#ifdef TM2X_AFS
    if(kosdec_afs_get(&archive, 0, &member))
        goto done;
    if(file ? kosdec_tm2x_open_afs(&movie, &member) :
       kosdec_tm2x_open_disc_async(&movie, &disc, member.offset, member.bytes, 4000))
        goto done;
#endif
    if(vid_init_checked(DM_640x480, PM_RGB565) || pvr_init_defaults())
        goto done;
    if(movie.audio && snd_stream_init_ex(2, 32768))
        goto display;
    kosdec_tm2x_view_t view = {0, 0, 640, 480, 1024 * 1024};
    kosdec_tm2x_player_t *player = kosdec_tm2x_create(&movie, &view);
    if(player) {
        int rc;
        while(!(rc = kosdec_tm2x_poll(player))) {
            maple_device_t *pad = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
            const cont_state_t *state = pad ? maple_dev_status(pad) : NULL;
            if(state && (state->buttons & CONT_START))
                break;
            /* One picture can take several polls (read, DMA, display).
               Yield to runnable work without sleeping a tick per stage. */
            thd_pass();
        }
        if(kosdec_tm2x_close(&player)) {
            printf("Movie resources not retired; retaining until reset.\n");
            for(;;)
                thd_sleep(1000);
        }
        result = rc < 0;
    }
    if(movie.audio)
        snd_stream_shutdown();
display:
    pvr_shutdown();
done:
    while(kosdec_tm2x_disc_close(&disc))
        thd_sleep(1);
    if(file)
        fclose(file);
    if(fd != FILEHND_INVALID)
        fs_close(fd);
    free(cache);
    return result;
}
