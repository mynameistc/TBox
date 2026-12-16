XBE_TITLE = TBox
GEN_XISO =
SRCS = $(CURDIR)/src/main.c $(CURDIR)/src/gfx.c $(CURDIR)/src/ui.c $(CURDIR)/src/games.c $(CURDIR)/src/ftp.c $(CURDIR)/src/gpu.c $(CURDIR)/src/https.c $(CURDIR)/src/artdl.c $(CURDIR)/src/dialogs.c $(CURDIR)/src/files.c $(CURDIR)/src/xsys.c $(CURDIR)/src/icons_data.c $(CURDIR)/build/font_data.c
NXDK_DIR ?= $(CURDIR)/../nxdk
NXDK_SDL = y
NXDK_NET = y
# lwIP's default is 4 sockets in all, which FTP alone used up (the server, a
# client, its passive listener and a transfer), so FileZilla's second
# connection and box art downloads failed with "accept failed (errno 23)"
CFLAGS += -DMEMP_NUM_NETCONN=24 -DMEMP_NUM_TCP_PCB=24 -DMEMP_NUM_TCP_PCB_LISTEN=12
SHADER_OBJS = src/shaders/vs.inl src/shaders/ps.inl
# mbedTLS (Apache 2.0), for downloading box art over HTTPS
MBEDTLS_SRCS = $(wildcard $(CURDIR)/third_party/mbedtls/library/*.c)
SRCS += $(MBEDTLS_SRCS)
# nxdk's compiler looks like Windows to mbedTLS; build it as plain C instead
$(MBEDTLS_SRCS:.c=.obj): CFLAGS += -U_WIN32 -U_MSC_VER
CFLAGS += -I$(CURDIR)/src -I$(CURDIR)/src/shaders -O2 -Wall -Wno-unused-function
CFLAGS += -I$(CURDIR)/third_party/mbedtls/include -DMBEDTLS_CONFIG_FILE='"tbox_mbedtls_config.h"'

# the font is built into the XBE; made before anything compiles
$(shell mkdir -p build; [ -s build/font_data.c ] && [ build/font_data.c -nt data/font.ttf ] || (clang -o build/bin2c tools/bin2c.c && build/bin2c data/font.ttf font_ttf > build/font_data.c))

include $(NXDK_DIR)/Makefile
