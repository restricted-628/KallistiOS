#Uncomment when debugging
#DEBUGBUILD = true

TARGET = pvrtex
VQ_DIR = ../../addons/libvq
VQ_LIB = $(VQ_DIR)/libvq.a
OBJS = stb_image_impl.o stb_image_write_impl.o optparse_impl.o dither.o palette.o \
	file_common.o file_pvr.o file_pvm.o file_tex.o file_dctex.o pvr_texture_cli.o pvr_texture_decoder.o


CPPFLAGS = -Ilibavutil -I. -I$(VQ_DIR) -DCONFIG_MEMORY_POISONING=0 -DHAVE_FAST_UNALIGNED=0
CXXFLAGS = -Wall -Wextra -Wno-unused-parameter -Wno-sign-compare

ifeq ($(DEBUGBUILD), true)
    CXXFLAGS += -Og -pg -g
else
    CXXFLAGS += -O3
endif

CFLAGS := $(CXXFLAGS) -Wno-pointer-sign -std=gnu17

define textSegment2Header
	mkdir -p info
	awk '/$1/,/--------------------------------------------------------------------------/' README > $2/$3.txt
	$(KOS_BASE)/utils/bin2c/bin2c $2/$3.txt $2/$3.h $(3)_txt
	rm $2/$3.txt
endef

.PHONY: all clean FORCE_VQ test-pvm

all: $(TARGET) README

test-pvm: $(TARGET) pvrtex-libvq
	python3 approvaltest/pvm.py ./$(TARGET) ./pvrtex-libvq

$(TARGET): main.o $(OBJS) $(VQ_LIB)
	$(CXX) $(CXXFLAGS) -o $@ $^

# Opt-in alternate trainer through the same encoder library.
pvrtex-libvq: main_alt.o $(OBJS) $(VQ_LIB)
	$(CXX) $(CXXFLAGS) -o $@ $^

$(VQ_LIB): FORCE_VQ
	$(MAKE) -C $(VQ_DIR) CFLAGS="$(CFLAGS)"

main_alt.o: main.c info/options.h info/examples.h $(VQ_DIR)/pvr_texture_encoder.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -DPVRTEX_LIBVQ -c $< -o $@

main.o main_alt.o: ../kmgenc/kmg.h file_common.h
main.o main_alt.o file_pvm.o: file_pvm.h
main.o: main.c info/options.h info/examples.h $(VQ_DIR)/pvr_texture_encoder.h
$(OBJS): $(VQ_DIR)/pvr_texture_encoder.h

clean:
	rm -f $(TARGET) $(OBJS) main.o main_alt.o README pvrtex-libvq

README: readme_unformatted.txt
	fmt -s readme_unformatted.txt > README

install: all
	install -m 755 $(TARGET) $(DC_TOOLS_BASE)/

info/options.h: README Makefile
	$(call textSegment2Header,Command Line Options:,info,options)

info/examples.h: README Makefile
	$(call textSegment2Header,Usage Examples:,info,examples)

bash-completion-dir: 
	mkdir -p ~/.local/share/bash-completion/completions
	

install-bash-completion: bash-completion-dir
	install pvrtex-completion.bash ~/.local/share/bash-completion/completions/pvrtex.bash
