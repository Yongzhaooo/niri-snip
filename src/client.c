/* niri-snip: the command a key binding runs. It tells the resident niri-snipd what to do and
 * starts it first if it is not running. Plain C and no libraries, so it starts in well under a
 * millisecond: this is the part that runs on every key press. */
#define _GNU_SOURCE
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static void usage(FILE *out) {
    fputs("usage: niri-snip            select an area (overlay with toolbar)\n"
          "       niri-snip pin        pin the selection, or else the picture on the clipboard\n"
          "       niri-snip pin FILE   pin a picture file\n"
          "       niri-snip unpin      close all pins\n"
          "       niri-snip cancel     close the overlay\n"
          "       niri-snip --help\n",
          out);
}

int main(int argc, char **argv) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);

    const char *verb = "snip", *file = NULL;
    if (argc == 1) {
    } else if (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) {
        usage(stdout);
        return 0;
    } else if (argc == 2 && (!strcmp(argv[1], "pin") || !strcmp(argv[1], "unpin") || !strcmp(argv[1], "cancel"))) {
        verb = argv[1];
    } else if (argc == 3 && !strcmp(argv[1], "pin")) {
        verb = "pin";
        file = argv[2];
    } else {
        usage(stderr);
        return 2;
    }

    char path[PATH_MAX];
    if (file) { /* the daemon has another working directory */
        if (!realpath(file, path)) {
            perror(file);
            return 1;
        }
        if (strchr(path, '\n')) {
            fprintf(stderr, "niri-snip: unsupported file name\n");
            return 1;
        }
    }

    const char *dir = getenv("XDG_RUNTIME_DIR"), *display = getenv("WAYLAND_DISPLAY");
    if (!dir || !display) {
        fprintf(stderr, "niri-snip: XDG_RUNTIME_DIR or WAYLAND_DISPLAY is not set\n");
        return 1;
    }
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    snprintf(addr.sun_path, sizeof addr.sun_path, "%s/niri-snipd-%s", dir, display);

    /* The time of the key press travels with the command, for the daemon's timing lines. */
    char line[PATH_MAX + 64];
    long long us = t.tv_sec * 1000000LL + t.tv_nsec / 1000;
    int len = file ? snprintf(line, sizeof line, "%s %lld %s\n", verb, us, path)
                   : snprintf(line, sizeof line, "%s %lld\n", verb, us);

    /* Up to 3 s: the daemon needs a moment to come up when this is the first call. */
    for (int i = 0; i < 600; i++) {
        int s = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (!connect(s, (struct sockaddr *)&addr, sizeof addr)) {
            int ok = write(s, line, len) == len;
            close(s);
            return !ok;
        }
        close(s);
        if (!i && !fork()) { /* start the daemon: our own path plus "d" */
            char self[4096];
            ssize_t n = readlink("/proc/self/exe", self, sizeof self - 2);
            if (n < 0)
                _exit(1);
            self[n] = 'd';
            self[n + 1] = 0;
            setsid();
            execl(self, self, (char *)0);
            _exit(1);
        }
        usleep(5000);
    }
    fprintf(stderr, "niri-snip: cannot reach niri-snipd (is it installed next to niri-snip?)\n");
    return 1;
}
