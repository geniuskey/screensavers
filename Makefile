# GALLERY screensavers — one .scr per artwork.
#
#   make            build every build/win/<id>-<slug>.scr (cross-compiled with mingw-w64)
#   make snap       build the macOS snapshot tools build/mac/<id>-<slug>
#   make ART=005-interference win   build a single artwork

ARTS   := $(if $(ART),$(ART),$(notdir $(basename $(wildcard src/art/*.c))))
CORE   := src/core/ss.c src/core/present.c src/core/ssgl.c src/core/c2d.c
HDRS   := $(wildcard src/core/*.h)

WINCC   ?= x86_64-w64-mingw32-gcc
WINDRES ?= x86_64-w64-mingw32-windres
CFLAGS  ?= -O2 -std=c11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
WINLIBS := -lopengl32 -lgdi32 -luser32 -ladvapi32 -lshell32

.PHONY: all win snap clean
.PRECIOUS: build/win/%.res.o
all: win

win: $(ARTS:%=build/win/%.scr)

build/win/%.scr: src/art/%.c $(CORE) $(HDRS) src/host/win32.c build/win/%.res.o
	$(WINCC) $(CFLAGS) -mwindows -static -s -o $@ src/host/win32.c $(CORE) $< build/win/$*.res.o $(WINLIBS)

build/win/%.res.o: src/art/%.c tools/rc.sh src/host/app.manifest
	@mkdir -p build/win
	tools/rc.sh $< > build/win/$*.rc
	$(WINDRES) -c 65001 -O coff -i build/win/$*.rc -o $@

snap: $(ARTS:%=build/mac/%)

build/mac/%: src/art/%.c $(CORE) $(HDRS) src/host/snap_mac.c
	@mkdir -p build/mac
	clang $(CFLAGS) -Wno-deprecated-declarations -o $@ src/host/snap_mac.c $(CORE) $< -framework OpenGL

clean:
	rm -rf build
