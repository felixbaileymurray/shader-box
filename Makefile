PKGS = libdrm gbm egl glesv2 alsa
CFLAGS ?= -O2 -Wall
shaderbox: shaderbox.c
	$(CC) $(CFLAGS) -o $@ $< $$(pkg-config --cflags --libs $(PKGS)) -lm
install: shaderbox
	install -d /opt/shaderbox/shaders
	install -m 755 shaderbox /opt/shaderbox/
	install -m 644 shaders/*.frag /opt/shaderbox/shaders/
clean:
	rm -f shaderbox
.PHONY: install clean
