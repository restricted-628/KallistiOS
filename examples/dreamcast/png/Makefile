
TARGET = example.elf
OBJS = example.o wfont.o romdisk.o 
KOS_ROMDISK_DIR = romdisk

all: rm-elf $(TARGET)

include $(KOS_BASE)/Makefile.rules

KOS_LOCAL_CFLAGS = -I$(KOS_BASE)/addons/zlib
	
clean: rm-elf
	-rm -f $(OBJS)
	
rm-elf:
	-rm -f $(TARGET) romdisk.*

ifneq ($(KOS_SYSROOT),$(KOS_PORTS))
PNG_LIBS = -limageload -lpng -lkos-zlib -lz
else
PNG_LIBS = -lpng -lz
endif

$(TARGET): $(OBJS) 
	kos-cc -o $(TARGET) $(OBJS) $(PNG_LIBS)

wfont.o: wfont.bin
	$(KOS_BASE)/utils/bin2o/bin2o wfont.bin wfont wfont.o

run: $(TARGET)
	$(KOS_LOADER) $(TARGET)

dist: $(TARGET)
	-rm -f $(OBJS) romdisk_boot.img
	$(KOS_STRIP) $(TARGET)


