# 2AMate renderer build (DRM native, LVGL, touch)
CC      = gcc
CFLAGS  = -O2 -std=gnu11 -I/usr/include/libdrm -Irenderer -I/usr/include/freetype2 \
          -Wno-error=incompatible-pointer-types
LDLIBS  = -lEGL -lGLESv2 -lgbm -ldrm -lm -lpthread -lfreetype
TARGET  = native_renderer_drm
LVGL_SRC = $(shell find renderer/lvgl/src -name '*.c')
SRCS     = renderer/native_renderer_drm.c renderer/touch_input.c $(LVGL_SRC)

all: $(TARGET)

$(TARGET): $(SRCS)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDLIBS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
