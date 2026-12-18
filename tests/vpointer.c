/* Virtual pointer for the end-to-end test: a keyboard-less stand-in for a mouse, driven by
 * commands on stdin (wlr-virtual-pointer). Usage: vpointer WIDTH HEIGHT  (the logical size of the
 * output; positions are given in the same units).
 *
 *   m X Y   move to X,Y        d / u   left button down / up
 *   R / U   right button down / up
 *   w N     wheel, N notches (negative scrolls up, which zooms a pin in)
 *   s MS    sleep MS milliseconds
 */
#include "vpointer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

#define BTN_LEFT 0x110
#define BTN_RIGHT 0x111

static struct zwlr_virtual_pointer_manager_v1 *manager;

static void on_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface,
                      uint32_t version) {
    if (!strcmp(interface, "zwlr_virtual_pointer_manager_v1"))
        manager = wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, 1);
}
static void on_global_remove(void *data, struct wl_registry *registry, uint32_t name) {}
static const struct wl_registry_listener listener = {on_global, on_global_remove};

static uint32_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

int main(int argc, char **argv) {
    if (argc < 3)
        return 2;
    struct wl_display *display = wl_display_connect(NULL);
    if (!display)
        return 1;
    wl_registry_add_listener(wl_display_get_registry(display), &listener, NULL);
    wl_display_roundtrip(display);
    if (!manager) {
        puts("the compositor has no virtual pointer");
        return 3;
    }
    struct zwlr_virtual_pointer_v1 *pointer = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager, NULL);
    const int width = atoi(argv[1]), height = atoi(argv[2]);
    char cmd[8];
    int x, y;
    while (scanf("%7s", cmd) == 1) {
        switch (cmd[0]) {
        case 'm':
            if (scanf("%d %d", &x, &y) != 2)
                return 2;
            zwlr_virtual_pointer_v1_motion_absolute(pointer, now_ms(), x, y, width, height);
            break;
        case 'd':
        case 'u': zwlr_virtual_pointer_v1_button(pointer, now_ms(), BTN_LEFT, cmd[0] == 'd'); break;
        case 'R':
        case 'U': zwlr_virtual_pointer_v1_button(pointer, now_ms(), BTN_RIGHT, cmd[0] == 'R'); break;
        case 'w':
            if (scanf("%d", &x) != 1)
                return 2;
            zwlr_virtual_pointer_v1_axis_source(pointer, WL_POINTER_AXIS_SOURCE_WHEEL);
            zwlr_virtual_pointer_v1_axis_discrete(pointer, now_ms(), WL_POINTER_AXIS_VERTICAL_SCROLL,
                                                  wl_fixed_from_int(15 * x), x);
            break;
        case 's': {
            if (scanf("%d", &x) != 1)
                return 2;
            struct timespec t = {x / 1000, (x % 1000) * 1000000L};
            nanosleep(&t, NULL);
            continue; /* no frame for a pause */
        }
        default: fprintf(stderr, "vpointer: unknown command %s\n", cmd); return 2;
        }
        zwlr_virtual_pointer_v1_frame(pointer);
        wl_display_roundtrip(display);
    }
    return 0;
}
