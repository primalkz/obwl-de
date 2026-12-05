PREFIX ?= /usr/local
BUILD ?= build
AS_USER := $(if $(SUDO_USER),sudo -u $(SUDO_USER))
MESON ?= $(if $(and $(SUDO_USER),$(wildcard /usr/bin/meson)),/usr/bin/meson,meson)

all:
	@[ -f $(BUILD)/build.ninja ] || $(AS_USER) $(MESON) setup $(BUILD) --prefix=$(PREFIX)
	$(AS_USER) ninja -C $(BUILD)

labwc:
	$(AS_USER) packaging/build-labwc.sh

install: all labwc
	$(MESON) install -C $(BUILD)
	install -Dm755 $(BUILD)/labwc $(DESTDIR)$(PREFIX)/bin/labwc

uninstall:
	ninja -C $(BUILD) uninstall

clean:
	rm -rf $(BUILD)

.PHONY: all labwc install uninstall clean
