ARCH ?= $(shell uname -m)
TRIPLE := $(ARCH)-w64-mingw32
DLLTOOL_MACHINE_x86_64 := i386:x86-64
DLLTOOL_MACHINE_aarch64 := arm64
DLLTOOL_MACHINE := $(DLLTOOL_MACHINE_$(ARCH))

TINY386_COMMIT := 157cd7020b14fa30c8ae24fccb2fe1be2d6c856d
TINY386_SHA256 := 33744d867fac7c048542b237441cccd194fc038390f9353a76c9d709aa111b74
TINY386_URL := https://github.com/hchunhui/tiny386/archive/$(TINY386_COMMIT).tar.gz

WINE_INCLUDE ?= /usr/include/wine
CC := clang --target=$(TRIPLE)
CLANG_INCLUDE := $(shell clang -print-resource-dir)/include
B := build/$(ARCH)
T := build/tiny386-$(TINY386_COMMIT)

CFLAGS ?= -O2
CPPFLAGS := -nostdinc -isystem $(CLANG_INCLUDE) -isystem $(WINE_INCLUDE)/msvcrt -isystem $(WINE_INCLUDE)/windows \
	-isystem build/include -D_ACRTIMP= -D__WINESRC__
TINY386_FLAGS := -I$(T) -include compat.h -I. -DI386_ENABLE_FPU -DI386_ENABLE_MMX -DI386_ENABLE_SSE -DI386_ENABLE_SSE2 \
	-DI386_ENABLE_SSE3 -DI386_ENABLE_SSSE3 -Wno-everything
ALL_CFLAGS := $(CFLAGS) -fno-strict-aliasing -fwrapv -mno-stack-arg-probe

OBJS := $(B)/wowtiny386.o $(B)/crt.o $(B)/i386.o $(B)/fpu.o

all: $(B)/wowtiny386.dll

$(T)/.patched: tiny386.patch
	@mkdir -p build
	test -f build/tiny386-$(TINY386_COMMIT).tar.gz || curl -fsSL -o build/tiny386-$(TINY386_COMMIT).tar.gz $(TINY386_URL)
	echo "$(TINY386_SHA256)  build/tiny386-$(TINY386_COMMIT).tar.gz" | sha256sum -c --quiet
	rm -rf $(T)
	tar -xzf build/tiny386-$(TINY386_COMMIT).tar.gz -C build
	patch -d $(T) -Np1 -i ../../tiny386.patch
	touch $@

$(B)/i386.o: $(T)/.patched compat.h
	@mkdir -p $(B)
	$(CC) $(CPPFLAGS) $(TINY386_FLAGS) $(ALL_CFLAGS) -c $(T)/i386.c -o $@

$(B)/fpu.o: $(T)/.patched compat.h
	@mkdir -p $(B)
	$(CC) $(CPPFLAGS) $(TINY386_FLAGS) $(ALL_CFLAGS) -c $(T)/fpu.c -o $@

$(B)/wowtiny386.o: wowtiny386.c $(T)/.patched build/include/wine
	@mkdir -p $(B)
	$(CC) $(CPPFLAGS) -I$(T) $(ALL_CFLAGS) -Wall -c $< -o $@

$(B)/crt.o: crt.c compat.h
	@mkdir -p $(B)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -Wall -c $< -o $@

$(B)/lib%.a: %.def
	@mkdir -p $(B)
	llvm-dlltool -m $(DLLTOOL_MACHINE) -d $< -l $@

$(B)/wowtiny386.dll: $(OBJS) wowtiny386.def $(B)/libntdll.a $(B)/libwow64.a
	$(CC) -fuse-ld=lld -nostdlib -shared -o $@ $(OBJS) wowtiny386.def $(B)/libntdll.a $(B)/libwow64.a \
		-Wl,--entry=DllMain -Wl,--subsystem,native

tests: build/tests/hello.exe

build/tests/%.exe: tests/%.c
	@mkdir -p build/tests
	i686-w64-mingw32-gcc -O2 -o $@ $<

PREFIX := $(CURDIR)/build/prefix
WINE_ENV := WINEPREFIX=$(PREFIX) WINEDLLOVERRIDES='mscoree,mshtml=;winemenubuilder.exe=d' WINEDEBUG=-all DISPLAY= WAYLAND_DISPLAY=

check: $(B)/wowtiny386.dll build/tests/hello.exe
	test -d $(PREFIX)/drive_c || $(WINE_ENV) wineboot -i
	cp -f $(B)/wowtiny386.dll $(PREFIX)/drive_c/windows/system32/
	$(WINE_ENV) wine reg add 'HKLM\Software\Microsoft\Wow64\x86' /ve /d wowtiny386.dll /f
	$(WINE_ENV) wine build/tests/hello.exe

clean:
	rm -rf $(B) build/tests

.PHONY: all tests check clean

build/include/wine:
	@mkdir -p build/include
	ln -sfn $(WINE_INCLUDE) $@
