TITLE      := Wave Player
VERSION    := 2.00
TITLE_ID   := MWPL00001
CONTENT_ID := IV0000-MWPL00001_00-WAVEPLAYER000001
LIBS       := -lc -lkernel -lc++ -lSceVideoOut -lScePad -lSceUserService -lSceAudioOut -lSceNet -lSceSysmodule -lSceImeDialog -lSceCommonDialog -lSceHttp -lSceSsl

TOOLCHAIN  := $(OO_PS4_TOOLCHAIN)
SRCDIR     := mcplayer
INTDIR     := build
ASSETS     := $(wildcard assets/images/* assets/misc/* assets/audio/* assets/fonts/* assets/videos/*)
LIBMODULES := sce_module/libc.prx sce_module/libSceFios2.prx
CPPFILES   := $(wildcard $(SRCDIR)/*.cpp)
OBJS       := $(patsubst $(SRCDIR)/%.cpp,$(INTDIR)/%.o,$(CPPFILES))

CFLAGS     := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include
CXXFLAGS   := $(CFLAGS) -isystem $(TOOLCHAIN)/include/c++/v1 -O2
LDFLAGS    := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x --eh-frame-hdr -L$(TOOLCHAIN)/lib $(LIBS) $(TOOLCHAIN)/lib/crt1.o

CXX := clang++
LD  := ld.lld
CDIR := linux

all: $(CONTENT_ID).pkg

$(CONTENT_ID).pkg: pkg.gp4
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core pkg_build $< .

pkg.gp4: eboot.bin sce_sys/about/right.sprx sce_sys/param.sfo sce_sys/icon0.png sce_sys/pic0.png $(LIBMODULES) $(ASSETS)
	$(TOOLCHAIN)/bin/$(CDIR)/create-gp4 -out $@ --content-id=$(CONTENT_ID) --files "$^"

sce_module/%.prx: $(TOOLCHAIN)/samples/graphics/sce_module/%.prx
	@mkdir -p sce_module && cp $< $@

sce_sys/about/right.sprx: $(TOOLCHAIN)/samples/graphics/sce_sys/about/right.sprx
	@mkdir -p sce_sys/about && cp $< $@

sce_sys/param.sfo: Makefile
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_new $@
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(VERSION)'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 0
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(TOOLCHAIN)/bin/$(CDIR)/PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(VERSION)'

eboot.bin: $(OBJS)
	$(LD) $(OBJS) -o $(INTDIR)/wave.elf $(LDFLAGS)
	$(TOOLCHAIN)/bin/$(CDIR)/create-fself -in=$(INTDIR)/wave.elf -out=$(INTDIR)/wave.oelf --eboot "eboot.bin" --paid 0x3800000000000011

$(INTDIR)/%.o: $(SRCDIR)/%.cpp
	@mkdir -p $(INTDIR)
	$(CXX) $(CXXFLAGS) -o $@ $<

clean:
	rm -rf $(INTDIR) eboot.bin pkg.gp4 sce_sys/param.sfo sce_module sce_sys/about *.pkg
