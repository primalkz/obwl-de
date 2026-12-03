PREFIX ?= /usr/local
BUILD ?= build
AS_USER := $(if $(SUDO_USER),sudo -u $(SUDO_USER))

all:
	@[ -f $(BUILD)/build.ninja ] || $(AS_USER) meson setup $(BUILD) --prefix=$(PREFIX)
	$(AS_USER) ninja -C $(BUILD)

labwc:
	$(AS_USER) packaging/build-labwc.sh

install: all labwc
	meson install -C $(BUILD)
	install -Dm755 $(BUILD)/labwc $(DESTDIR)$(PREFIX)/bin/labwc

uninstall:
	ninja -C $(BUILD) uninstall

clean:
	rm -rf $(BUILD)

.PHONY: all labwc install uninstall clean
