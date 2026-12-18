# niri-snip: make, make install PREFIX=/usr DESTDIR=..., make uninstall, make test, make clean
PREFIX   ?= /usr/local
DESTDIR  ?=
BINDIR   ?= $(PREFIX)/bin
CC       ?= cc
CXX      ?= c++
CFLAGS   ?= -O2
CXXFLAGS ?= -O3
# Headers and libraries that have no pkg-config file; override when they live elsewhere.
KF6_INCLUDE      ?= /usr/include/KF6/KGuiAddons
LAYERSHELL_INCLUDE ?= /usr/include
LDLIBS_KDE ?= -lKF6GuiAddons -lLayerShellQtInterface

B := build
QT_PKGS := Qt6Gui Qt6Network wayland-client
QT_CFLAGS := $(shell pkg-config --cflags $(QT_PKGS) 2>/dev/null)
QT_LIBS   := $(shell pkg-config --libs $(QT_PKGS) 2>/dev/null)
HEADERS := $(wildcard src/*.h)

all: $(B)/niri-snip $(B)/niri-snipd

$(B):
	mkdir -p $@

# Wayland protocol glue, generated from the XML in protocols/.
$(B)/screencopy.h: protocols/wlr-screencopy-unstable-v1.xml | $(B)
	wayland-scanner client-header $< $@
$(B)/screencopy-protocol.c: protocols/wlr-screencopy-unstable-v1.xml | $(B)
	wayland-scanner private-code $< $@
$(B)/%.o: $(B)/%.c
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/niri-snip: src/client.c | $(B)
	$(CC) $(CFLAGS) $(LDFLAGS) $< -o $@

$(B)/main.o: src/main.cpp $(HEADERS) $(B)/screencopy.h | $(B)
	$(CXX) -std=c++20 $(CXXFLAGS) -fPIC -I$(B) -I$(KF6_INCLUDE) -I$(LAYERSHELL_INCLUDE) $(QT_CFLAGS) -c $< -o $@

$(B)/niri-snipd: $(B)/main.o $(B)/screencopy-protocol.o
	$(CXX) $(LDFLAGS) $^ -o $@ $(QT_LIBS) $(LDLIBS_KDE)

install: all
	install -Dm755 $(B)/niri-snip  $(DESTDIR)$(BINDIR)/niri-snip
	install -Dm755 $(B)/niri-snipd $(DESTDIR)$(BINDIR)/niri-snipd

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/niri-snip $(DESTDIR)$(BINDIR)/niri-snipd

# End-to-end test in a nested Niri; see tests/e2e.py. Needs niri, mpv, dbus-run-session, wl-clipboard,
# python-pillow, and wtype and grim on PATH.
$(B)/vpointer.h: protocols/wlr-virtual-pointer-unstable-v1.xml | $(B)
	wayland-scanner client-header $< $@
$(B)/vpointer-protocol.c: protocols/wlr-virtual-pointer-unstable-v1.xml | $(B)
	wayland-scanner private-code $< $@
$(B)/vpointer: tests/vpointer.c $(B)/vpointer.h $(B)/vpointer-protocol.o
	$(CC) $(CFLAGS) -I$(B) tests/vpointer.c $(B)/vpointer-protocol.o -o $@ $(shell pkg-config --cflags --libs wayland-client)

test: all $(B)/vpointer
	python3 -B -I tests/e2e.py $(B)

clean:
	rm -rf $(B)

.PHONY: all install uninstall test clean
.SECONDARY:
