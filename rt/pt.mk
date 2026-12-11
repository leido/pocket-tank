# pt.mk - pocket-tank's simulator, built for the Surface RT on the platform in
# rt/ instead of SDL3.
#
# Appended to upstream's sim/Makefile (`make -f Makefile -f rt/pt.mk`): the
# same objects and the same tests. rt/include/SDL3/SDL.h stands in for SDL3's
# header (the simulator's two files that include it need about forty entry
# points), and the link takes the platform: pt_sdl.c over pt_win.c (a wl_shm
# window the compositor scales, its frames as dmabufs where it can), pt_input.c
# (wl_touch as the finger), pt_audio.c (the mixer to ALSA), and xdg-shell,
# viewporter, presentation-time and linux-dmabuf from wayland-scanner.
#
# Variables (from the environment or the command line):
#   RT_DIR    rt/ (default: where this file is)
#   RT_ARCH   a name for the build directory (host, armv7)
#   PTCC      the compiler (default: the Makefile's, cc)
#   XML_DIR   wayland-protocols' directory (stable/xdg-shell, unstable/linux-dmabuf, ...)
#   PT_CFLAGS flags for the platform's own files (default: the Makefile's -O2 -std=c11)
#   PT_OPT    the simulator's optimization level (default: -O2, upstream's)
#
# wp_presentation (stable/presentation-time) says when each frame was shown: the
# commits are placed just after a refresh, so the compositor has a whole one to
# take a frame to the glass (pt_win.c). zwp_linux_dmabuf_v1 (unstable/linux-dmabuf)
# hands the compositor the frames as dmabufs, for the GPU to read where they lie.

RT_DIR   := $(patsubst %/,%,$(dir $(realpath $(lastword $(MAKEFILE_LIST)))))
RT_ARCH  ?= host
RT_BLD   := $(RT_DIR)/build/$(RT_ARCH)
RT_GEN   := $(RT_DIR)/build/gen
PTCC     ?= $(CC)
PT_OPT     ?= -O2
PT_CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers

XML_DIR  ?= /usr/share/wayland-protocols
PT_XML   := stable/xdg-shell/xdg-shell.xml stable/viewporter/viewporter.xml stable/presentation-time/presentation-time.xml unstable/linux-dmabuf/linux-dmabuf-unstable-v1.xml
PT_NAMES := $(basename $(notdir $(PT_XML)))
PT_GEN_H := $(addprefix $(RT_GEN)/,$(addsuffix -client-protocol.h,$(PT_NAMES)))
PT_OBJS  := $(addprefix $(RT_BLD)/,pt_sdl.o pt_win.o pt_input.o pt_audio.o $(addprefix gen-,$(addsuffix .o,$(PT_NAMES))))

CC      := $(PTCC)
CFLAGS  := $(subst -O2,$(PT_OPT),$(CFLAGS))     # the optimization the simulator's own files are built with (PT_OPT)
CFLAGS  += -I$(RT_DIR)/include -I$(RT_DIR) -DPT_TILES -DPT_ZH_NAME     # PT_TILES: rt/patches/0001 (the frame drawn into the window's buffer, only what changed, rt/pt_tiles.h)
LDFLAGS := $(PT_OBJS) -lwayland-client -lxkbcommon -lasound -lm
LDFLAGS += $(PT_EXTRA_LDFLAGS)

$(OUT): $(PT_OBJS)

$(RT_BLD)/pt_%.o: $(RT_DIR)/pt_%.c $(RT_DIR)/pt_internal.h $(PT_GEN_H)
	@mkdir -p $(RT_BLD)
	$(PTCC) $(PT_CFLAGS) -I$(RT_DIR)/include -I$(RT_DIR) -I$(RT_GEN) -c $< -o $@

# a protocol's header, its code, and the object: wayland-scanner's, from its xml ($2) under a name ($1)
define PT_PROTOCOL
$(RT_GEN)/$(1)-client-protocol.h: $(XML_DIR)/$(2)
	@mkdir -p $(RT_GEN)
	wayland-scanner client-header $$< $$@
$(RT_GEN)/$(1)-protocol.c: $(XML_DIR)/$(2) $(RT_GEN)/$(1)-client-protocol.h
	wayland-scanner private-code $$< $$@
$(RT_BLD)/gen-$(1).o: $(RT_GEN)/$(1)-protocol.c $(PT_GEN_H)
	@mkdir -p $(RT_BLD)
	$(PTCC) $(PT_CFLAGS) -c $$< -o $$@
endef
$(foreach x,$(PT_XML),$(eval $(call PT_PROTOCOL,$(basename $(notdir $(x))),$(x))))
