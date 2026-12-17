TARGET = gdrom-direct-aica.elf
OBJS = direct-aica.o
KOS_CFLAGS += -I$(KOS_BASE)/kernel/arch/dreamcast/hardware

all: $(TARGET)

include $(KOS_BASE)/Makefile.rules

$(TARGET): $(OBJS) $(KOS_BASE)/lib/dreamcast/libkallisti.a
	kos-cc -Wl,-Map,$@.map -o $@ $(OBJS)

clean:
	rm -f $(TARGET) $(TARGET).map $(OBJS) playback.elf tones.afs

AFS_DIR = $(KOS_BASE)/addons/libkosdec/libAFS
.PHONY: playback
playback: playback.elf tones.afs

playback.elf: playback.c $(KOS_BASE)/lib/dreamcast/libkallisti.a \
	$(AFS_DIR)/src/afs.c $(AFS_DIR)/include/kosdec/afs.h \
	$(AFS_DIR)/include/kosdec/afs_gdstream.h
	kos-cc -I$(AFS_DIR)/include -o $@ playback.c $(AFS_DIR)/src/afs.c

tones.afs: tones.py
	python3 $<
