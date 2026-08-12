CC = gcc
CFLAGS = -O2 -std=gnu11
LDLIBS = -lgbm -lEGL -lGLESv2 -lm -lpthread -lcurl
TARGET = native_renderer
SRCS = native_renderer.c

.PHONY: all clean run install

all: $(TARGET)

$(TARGET): $(SRCS) cgltf.h stb_image.h linmath.h
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDLIBS) -I.

run: $(TARGET)
	./$(TARGET) $(MODEL)

clean:
	rm -f $(TARGET)

install:
	cp $(TARGET) /opt/vrm-renderer/
	cp vrm-native.service /etc/systemd/system/
	systemctl daemon-reload
	systemctl enable vrm-native
