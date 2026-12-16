XBE_TITLE = TBox
GEN_XISO =
SRCS = $(CURDIR)/src/main.c $(CURDIR)/src/gfx.c $(CURDIR)/src/ui.c $(CURDIR)/src/games.c $(CURDIR)/src/ftp.c $(CURDIR)/src/gpu.c $(CURDIR)/build/font_data.c
NXDK_DIR ?= $(CURDIR)/../nxdk
NXDK_SDL = y
NXDK_NET = y
SHADER_OBJS = src/shaders/vs.inl src/shaders/ps.inl
CFLAGS += -I$(CURDIR)/src -I$(CURDIR)/src/shaders -O2 -Wall -Wno-unused-function

# the font is built into the XBE; made before anything compiles
$(shell mkdir -p build; [ -s build/font_data.c ] && [ build/font_data.c -nt data/font.ttf ] || (clang -o build/bin2c tools/bin2c.c && build/bin2c data/font.ttf font_ttf > build/font_data.c))

include $(NXDK_DIR)/Makefile
