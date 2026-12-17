/* Dedicated movie owner. Start skips, optional second argument 0..3. */
#include <kos.h>
#include <kosdec/kvx.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    unsigned flags = argc > 2 ? strtoul(argv[2],NULL,10) : KVX_PLAIN;
    const char *path = argc > 1 ? argv[1] : "/cd/MOVIE.KVX";
    file_t fd = fs_open(path,O_RDONLY);
    if(fd == FILEHND_INVALID) return 1;
    int result = 1;
    kvx_disc disc = {0};
    void *cache = memalign(32,384*1024);
    pvr_init_params_t params = pvr_default_params;
    params.autosort_disabled = 1;
    if(!cache || kvx_disc_init(&disc,fd,cache,384*1024) ||
       vid_init_checked(DM_640x480,PM_RGB565) || pvr_init(&params))
        goto done;
    pvr_set_bg_color(0,0,0);
#ifdef KVX_BANKED
    if(snd_stream_init_ex(2,0))
        goto display;
    kvx_player *player = kvx_open_banked(&disc,flags);
#else
    if(snd_stream_init_ex(2,8192))
        goto display;
    kvx_player *player = kvx_open(&disc,flags);
#endif
    if(player) {
        int rc;
        while(!(rc = kvx_poll(player))) {
            maple_device_t *pad = maple_enum_type(0,MAPLE_FUNC_CONTROLLER);
            const cont_state_t *state = pad ? maple_dev_status(pad) : NULL;
            if(state && (state->buttons & CONT_START))
                break;
            thd_pass();
        }
        result = rc < 0;
        while(kvx_close(&player)) thd_sleep(1);
    }
    snd_stream_shutdown();
display:
    pvr_shutdown();
done:
    while(kvx_disc_close(&disc)) thd_sleep(1);
    free(cache);
    fs_close(fd);
    return result;
}
