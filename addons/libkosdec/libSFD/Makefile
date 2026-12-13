# Opt-in bounded video prototype; not part of aggregate addon builds.
.DEFAULT_GOAL := sh4
SH_CC ?= kos-cc
SH_AR ?= sh-elf-ar
HOST_CC ?= cc
ADX_ROOT ?= ../libADX
AFS_ROOT ?= ../libAFS
ADX_TEST_ARCHIVE ?= $(abspath $(BUILD))/adx/host-test/libADX-test.a
SHZ_ROOT ?= ../../libsh4zam/upstream
KOS_SOUND ?= ../../../kernel/arch/dreamcast/sound
BUILD ?= .build
SFD_FLYCAST_PAUSE ?= 0
ifeq ($(SFD_FLYCAST_PAUSE),1)
override BUILD := $(BUILD)/flycast-pause
INTERNAL_DEFS += -DMEDIA_SFD_FLYCAST_PAUSE
endif
FIXTURES ?= $(BUILD)/fixtures
AV_FIXTURES ?= $(FIXTURES)
AV_TAIL_FIXTURES ?= $(AV_FIXTURES)/tail
ADX_ARCHIVE ?= ../libADX/.build/sh4/libADX.a
PREFIX ?= $(KOS_BASE)/addons
# Specialize the repeated motion and reconstruction loops, not the player,
# demux or floating-point kernels. Respect explicit debug/size profiles.
ifeq ($(origin SH_CFLAGS),undefined)
$(BUILD)/sh4/decoder.o: private SH_CFLAGS := -O3
endif
SH_CFLAGS ?= -O2
HOST_CFLAGS ?= -O2
STRICT = -std=gnu17 -Wall -Wextra -Werror -fno-fast-math -ffp-contract=off -fno-lto
INCLUDES = -Iinclude -I$(ADX_ROOT)/include -isystem $(SHZ_ROOT)/include
NAMES = decoder demux convert idct player title title_workspace present
SOURCES = $(addprefix src/,$(addsuffix .c,$(NAMES)))
HEADERS = $(wildcard include/kosdec/*.h src/*.h)
ADX_HEADERS = $(wildcard $(ADX_ROOT)/include/kosdec/*.h)
SH_OBJS = $(addprefix $(BUILD)/sh4/,$(addsuffix .o,$(NAMES))) $(BUILD)/sh4/audio.o $(BUILD)/sh4/audio_stream.o $(BUILD)/sh4/playback.o $(BUILD)/sh4/playback_workspace.o $(BUILD)/sh4/player_joint.o $(BUILD)/sh4/player_disc_file.o $(BUILD)/sh4/mpv_playlist.o $(BUILD)/sh4/mpv_playlist_afs.o $(BUILD)/sh4/display_filter.o $(BUILD)/sh4/pvr_scene.o $(BUILD)/sh4/pvr_fx.o $(BUILD)/sh4/pvr_movie.o $(BUILD)/sh4/pvr_alpha.o $(BUILD)/sh4/pvr_playback.o $(BUILD)/sh4/system.o $(BUILD)/sh4/system_playback.o $(BUILD)/sh4/fx.o
HOST_FLAGS = $(HOST_CFLAGS) $(STRICT) $(INCLUDES) -DSHZ_TLS_MODEL=SHZ_TLS_PTHREAD
SHZ_SOURCE = $(SHZ_ROOT)/source/sw/shz_xmtrx_sw.c
CAPTURE_HOLD_MS ?= 0

.PHONY: sh4 install test sanitize display-filter-test fixture-test fixture-sanitize audio-test joint-test present-test system-test fx-test av-test audio-stream-test playback-test managed-playback-test disc-file-test file-joint-test mpv-playlist-test mpv-afs-test linked-mpv-test adx-host-archive idct-compare idct-visual-example video-example av-example clean FORCE
sh4: $(BUILD)/sh4/libSFD.a
.PHONY: plane-copy-test-elf
plane-copy-test-elf: $(BUILD)/sh4/plane-copy-test.elf
$(BUILD)/sh4/plane-copy-test.elf: tests/plane_copy.c src/plane_copy.h Makefile
	@mkdir -p $(@D)
	$(SH_CC) $(SH_CFLAGS) $(STRICT) $(INCLUDES) $< -lsh4zam -o $@
$(BUILD)/sh4/%.o: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SH_CC) $(SH_CFLAGS) $(STRICT) $(INCLUDES) $(INTERNAL_DEFS) -MD -MP -c $< -o $@
$(BUILD)/sh4/mpv_playlist_afs.o: INCLUDES += -I$(AFS_ROOT)/include
SFD_AUDIO_CONTROL_DEPS = $(KOS_SOUND)/snd_retained_pcm.h $(ADX_ROOT)/src/adx_gain_internal.h $(ADX_ROOT)/src/adx_legacy_gain_table.h \
    $(KOS_SOUND)/snd_retained_gain.h $(KOS_SOUND)/snd_retained_start_tl.h $(KOS_SOUND)/snd_retained_pan.h
$(BUILD)/sh4/audio_stream.o: INCLUDES += -I$(KOS_SOUND) -I$(ADX_ROOT)/src
$(BUILD)/sh4/audio_stream.o: $(SFD_AUDIO_CONTROL_DEPS)
ifeq ($(SFD_FLYCAST_PAUSE),1)
$(BUILD)/sh4/audio_stream.o: $(KOS_SOUND)/snd_ordinary_pcm16.h $(KOS_SOUND)/snd_flycast_pcm16_pause.h
endif
$(addprefix $(BUILD)/sh4/,audio.o audio_stream.o playback.o playback_workspace.o player.o player_joint.o): $(ADX_HEADERS)
$(BUILD)/sh4/libSFD.a: $(SH_OBJS)
	$(SH_AR) rcs $@ $^
install: sh4
	mkdir -p $(PREFIX)/include/kosdec $(PREFIX)/lib/dreamcast
	cp include/kosdec/*.h $(PREFIX)/include/kosdec/
	cp $(BUILD)/sh4/libSFD.a $(PREFIX)/lib/dreamcast/
$(BUILD)/host/shz.o: $(SHZ_SOURCE)
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_FLAGS) -Wno-newline-eof -c $< -o $@
$(BUILD)/host/video: tests/video.c $(SOURCES) src/idct_dual.c $(HEADERS) $(ADX_HEADERS) $(BUILD)/host/shz.o Makefile
	$(HOST_CC) $(HOST_FLAGS) -DMEDIA_MPEG_NUMERIC_TEST tests/video.c $(SOURCES) src/idct_dual.c $(BUILD)/host/shz.o -lm -pthread -o $@
$(BUILD)/host/idct-compare: tests/idct_compare.c src/decoder.c src/idct.c src/idct_dual.c $(HEADERS) $(BUILD)/host/shz.o Makefile
	$(HOST_CC) $(HOST_FLAGS) -DMEDIA_MPEG_IDCT_TEST tests/idct_compare.c src/decoder.c src/idct.c src/idct_dual.c $(BUILD)/host/shz.o -lm -pthread -o $@
idct-compare: $(BUILD)/host/idct-compare
	$(abspath $(BUILD))/host/idct-compare $(FIXTURES)/oracle.m1v 360 $(FIXTURES)/reference.yuv
$(BUILD)/host/color: tests/video.c src/convert.c $(HEADERS) $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -DMEDIA_COLOR_ONLY tests/video.c src/convert.c $(BUILD)/host/shz.o -lm -pthread -o $@
$(BUILD)/host/demux: tests/demux.c src/demux.c src/demux_internal.h include/kosdec/sfd.h
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(STRICT) -Iinclude tests/demux.c src/demux.c -o $@
$(BUILD)/host/player: tests/player.c src/player.c src/demux.c src/decoder.c src/idct.c $(HEADERS) $(ADX_HEADERS) $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) tests/player.c src/player.c src/demux.c src/decoder.c src/idct.c $(BUILD)/host/shz.o -lm -pthread -o $@
adx-host-archive:
	$(MAKE) -C $(ADX_ROOT) BUILD=$(abspath $(BUILD))/adx HOST_CC='$(HOST_CC)' \
	    HOST_CFLAGS='$(HOST_CFLAGS)' SHZ_INCLUDE=$(abspath $(SHZ_ROOT))/include $(ADX_TEST_ARCHIVE)
audio-test: adx-host-archive
	@mkdir -p $(BUILD)/host
	$(HOST_CC) $(HOST_CFLAGS) $(STRICT) -Iinclude -I$(ADX_ROOT)/include \
	    tests/audio.c src/audio.c $(ADX_TEST_ARCHIVE) -lm -o $(BUILD)/host/audio
	$(abspath $(BUILD))/host/audio
joint-test: $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -DMEDIA_SFD_JOINT_TEST tests/player.c src/player.c src/player_joint.c src/demux.c \
	    src/decoder.c src/idct.c $(ADX_ROOT)/src/joint.c $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/player-joint
	$(abspath $(BUILD))/host/player-joint $(FIXTURES)/movie.sfd 360
$(BUILD)/host/present: tests/present.c src/present.c src/present_internal.h src/plane_copy.h include/kosdec/sfd_present.h include/kosdec/sfd_mpeg.h Makefile
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(STRICT) -Iinclude tests/present.c src/present.c -o $@
av-test: adx-host-archive $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -DMEDIA_SFD_LINKED_PROGRAM_TEST tests/av.c src/player.c src/player_joint.c src/title.c src/title_workspace.c src/present.c src/audio.c src/demux.c src/decoder.c src/idct.c \
	    $(ADX_TEST_ARCHIVE) $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/av
	$(abspath $(BUILD))/host/av $(AV_FIXTURES)/av.sfd $(AV_FIXTURES)/av.adx
audio-stream-test: adx-host-archive $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -I$(KOS_SOUND) -I$(ADX_ROOT)/src -DMEDIA_SFD_AUDIO_STREAM_MOCK \
	    tests/audio_stream.c tests/audio_stream_mock.c src/audio_stream.c src/audio.c \
	    src/player.c src/present.c src/demux.c src/decoder.c src/idct.c \
	    $(ADX_TEST_ARCHIVE) $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/audio-stream
	$(abspath $(BUILD))/host/audio-stream $(AV_FIXTURES)/av.sfd $(AV_FIXTURES)/av.adx
managed-playback-test: PLAYBACK_PVR = -Itests/pvr_include -DMEDIA_SFD_PVR_PLAYBACK_TEST \
    tests/pvr_scene.c src/pvr_scene.c src/pvr_movie.c src/pvr_alpha.c src/pvr_playback.c src/convert.c
managed-playback-test: PLAYBACK_EXTRA = $(if $(FULL_ALPHA_AV_FIXTURE),"$(FULL_ALPHA_AV_FIXTURE)")
playback-test managed-playback-test: adx-host-archive $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -I$(KOS_SOUND) -I$(ADX_ROOT)/src -Itests/disc_include -DMEDIA_SFD_AUDIO_STREAM_MOCK -DMEDIA_SFD_PLAYBACK_TEST \
	    $(SYSTEM_TEST_MOCKS) src/system_playback.c tests/audio_stream.c tests/audio_stream_mock.c tests/disc_mock.c src/audio_stream.c src/audio.c src/playback.c \
	    src/playback_workspace.c src/title_workspace.c src/player.c src/player_joint.c src/player_disc_file.c src/title.c src/present.c src/demux.c src/decoder.c src/idct.c \
	    $(PLAYBACK_PVR) $(ADX_TEST_ARCHIVE) $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/$@
	$(abspath $(BUILD))/host/$@ $(AV_FIXTURES)/av.sfd $(AV_FIXTURES)/av.adx \
	    $(AV_TAIL_FIXTURES)/av.sfd $(AV_TAIL_FIXTURES)/av.adx $(PLAYBACK_EXTRA)
disc-file-test: $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -Itests/disc_include -DMEDIA_SFD_DISC_TEST \
	    tests/player.c tests/disc_mock.c src/player.c src/player_disc_file.c src/demux.c \
	    src/decoder.c src/idct.c $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/disc-file
	$(abspath $(BUILD))/host/disc-file $(AV_FIXTURES)/av.sfd 6
file-joint-test: $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -Itests/disc_include -DMEDIA_SFD_DISC_TEST -DMEDIA_SFD_JOINT_TEST \
	    tests/player.c tests/disc_mock.c src/player.c src/player_joint.c src/player_disc_file.c \
	    src/demux.c src/decoder.c src/idct.c $(ADX_ROOT)/src/joint.c $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/file-joint
	$(abspath $(BUILD))/host/file-joint $(AV_FIXTURES)/av.sfd 6
	$(HOST_CC) $(HOST_FLAGS) -Itests/disc_include -DMEDIA_SFD_MPV_FILE_JOINT_TEST \
	    tests/mpv_playlist.c tests/disc_mock.c src/mpv_playlist.c src/player.c src/player_joint.c \
	    src/player_disc_file.c src/demux.c src/decoder.c src/idct.c $(ADX_ROOT)/src/joint.c \
	    $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/mpv-file-joint
	$(abspath $(BUILD))/host/mpv-file-joint $(MPV_FIXTURE)
linked-mpv-test: $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) tests/linked_mpv.c src/player.c src/player_joint.c src/demux.c \
	    src/title.c src/present.c src/decoder.c src/idct.c $(ADX_ROOT)/src/joint.c $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/linked-mpv
	$(abspath $(BUILD))/host/linked-mpv $(MPV_FIXTURE)
mpv-playlist-test: $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -Itests/disc_include tests/mpv_playlist.c tests/disc_mock.c \
	    src/mpv_playlist.c src/player_disc_file.c src/player.c src/demux.c src/decoder.c \
	    src/idct.c $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/mpv-playlist
	$(abspath $(BUILD))/host/mpv-playlist $(MPV_FIXTURE)
mpv-afs-test: $(BUILD)/host/shz.o
	$(HOST_CC) $(HOST_FLAGS) -Itests/disc_include -I$(AFS_ROOT)/include -DMEDIA_SFD_MPV_AFS_TEST \
	    tests/mpv_playlist.c tests/mpv_afs.c tests/disc_mock.c src/mpv_playlist.c \
	    src/mpv_playlist_afs.c src/player_disc_file.c src/player.c src/demux.c src/decoder.c \
	    src/idct.c $(AFS_ROOT)/src/afs.c $(BUILD)/host/shz.o -lm -pthread -o $(BUILD)/host/mpv-afs
	$(abspath $(BUILD))/host/mpv-afs $(MPV_FIXTURE)
$(BUILD)/host/render: tests/render.c src/present.c src/present_internal.h src/plane_copy.h include/kosdec/sfd_present.h include/kosdec/sfd_mpeg.h Makefile
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_CFLAGS) $(STRICT) -Iinclude tests/render.c src/present.c -o $@
display-filter-test:
	@mkdir -p $(BUILD)/host
	$(HOST_CC) $(HOST_FLAGS) -Itests -DMEDIA_SFD_DISPLAY_FILTER_TEST \
	    tests/display_filter.c src/display_filter.c -lm -o $(BUILD)/host/display-filter
	$(abspath $(BUILD))/host/display-filter
$(BUILD)/host/pvr-scene: tests/pvr_scene.c tests/pvr_include/dc/pvr.h src/pvr_scene.c src/pvr_movie.c src/pvr_alpha.c $(SOURCES) $(HEADERS) $(ADX_HEADERS) $(BUILD)/host/shz.o Makefile
	@mkdir -p $(@D)
	$(HOST_CC) $(HOST_FLAGS) -Itests/pvr_include tests/pvr_scene.c src/pvr_scene.c src/pvr_movie.c src/pvr_alpha.c $(SOURCES) $(BUILD)/host/shz.o -lm -pthread -o $@
SYSTEM_TEST_MOCKS = -Itests/system_include tests/system_mock.c src/system.c
SYSTEM_TEST_HEADERS = $(wildcard tests/system_include/*/*.h) tests/system_mock.h
$(BUILD)/host/system: tests/system.c tests/system_mock.c src/system.c $(SOURCES) $(HEADERS) $(SYSTEM_TEST_HEADERS) $(ADX_HEADERS) $(BUILD)/host/shz.o Makefile
	$(HOST_CC) $(HOST_FLAGS) $(SYSTEM_TEST_MOCKS) tests/system.c $(SOURCES) $(BUILD)/host/shz.o -lm -pthread -o $@
system-test: $(BUILD)/host/system
	$(abspath $(BUILD))/host/system

$(BUILD)/host/fx: tests/fx.c tests/system_mock.c src/system.c src/fx.c src/pvr_fx.c tests/pvr_include/dc/pvr.h $(SOURCES) $(HEADERS) $(SYSTEM_TEST_HEADERS) $(ADX_HEADERS) $(BUILD)/host/shz.o Makefile
	$(HOST_CC) $(HOST_FLAGS) -D_XOPEN_SOURCE=700 -Wno-deprecated-declarations $(SYSTEM_TEST_MOCKS) \
	    -Itests/pvr_include tests/fx.c src/fx.c src/pvr_fx.c $(SOURCES) $(BUILD)/host/shz.o -lm -pthread -o $@
fx-test: $(BUILD)/host/fx
	$(abspath $(BUILD))/host/fx

present-test: $(BUILD)/host/present $(BUILD)/host/render $(BUILD)/host/pvr-scene
	$(abspath $(BUILD))/host/present
	$(abspath $(BUILD))/host/render
	$(abspath $(BUILD))/host/pvr-scene
test: $(BUILD)/host/color $(BUILD)/host/demux $(BUILD)/host/video present-test
	$(abspath $(BUILD))/host/video --numeric
	python3 tests/selector.py $(BUILD)/host --cc '$(HOST_CC)'
	$(abspath $(BUILD))/host/color
	$(abspath $(BUILD))/host/demux
fixture-test: $(BUILD)/host/video $(BUILD)/host/player
	$(abspath $(BUILD))/host/video $(FIXTURES)
	$(abspath $(BUILD))/host/player $(FIXTURES)/movie.sfd 360
sanitize:
	$(MAKE) test BUILD=$(BUILD)/sanitize HOST_CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer'
fixture-sanitize:
	$(MAKE) fixture-test BUILD=$(BUILD)/sanitize FIXTURES=$(abspath $(FIXTURES)) HOST_CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer'
# Rebuild the example on every request so fixture/config changes cannot reuse it.
video-example: sh4 FORCE
	@test -n "$(KOS_BASE)" && test "$(KOS_BASE)" = "$$(cd ../../.. && pwd)"
	@test -f "$(FIXTURES)/movie_data.h" || { echo 'Prepare a supplied SFD with ../tools/prepare-sfd-test.py first'; exit 1; }
	$(SH_CC) $(SH_CFLAGS) $(STRICT) $(INCLUDES) -I$(FIXTURES) \
	    -DCAPTURE_HOLD_MS=$(CAPTURE_HOLD_MS) -DMEDIA_OIX=1 examples/video/main.c \
	    $(BUILD)/sh4/libSFD.a -lsh4zam -lm -o $(BUILD)/sh4/sfd-video.elf \
	    -Wl,-Map,$(BUILD)/sh4/sfd-video.map
idct-visual-example: FORCE
	@test -n "$(KOS_BASE)" && test "$(KOS_BASE)" = "$$(cd ../../.. && pwd)"
	@test -f "$(FIXTURES)/movie_data.h" || { echo 'Prepare a supplied SFD with ../tools/prepare-sfd-test.py first'; exit 1; }
	@mkdir -p $(BUILD)/sh4
	$(SH_CC) $(SH_CFLAGS) $(STRICT) $(INCLUDES) -I$(FIXTURES) \
	    -DCAPTURE_HOLD_MS=$(CAPTURE_HOLD_MS) -DMEDIA_OIX=1 -DMEDIA_MPEG_IDCT_TEST \
	    examples/video/main.c src/decoder.c src/demux.c src/convert.c src/idct.c src/idct_dual.c \
	    -lsh4zam -lm -o $(BUILD)/sh4/sfd-idct-visual.elf
av-example: sh4 FORCE
	$(SH_CC) $(SH_CFLAGS) $(STRICT) $(INCLUDES) examples/video/av.c \
	    $(BUILD)/sh4/libSFD.a $(ADX_ARCHIVE) $(AV_LDFLAGS) -lm -o $(BUILD)/sh4/sfd-av.elf
clean:
	rm -rf $(BUILD)
FORCE:

-include $(SH_OBJS:.o=.d)
