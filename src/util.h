// Small helpers shared by the daemon sources.
#pragma once
#include <QtCore>
#include <time.h>

// Microseconds on the monotonic clock. The client sends the same clock with each command, so the
// daemon can report how long a key press took to show something.
inline qint64 nowUs() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000LL + t.tv_nsec / 1000;
}

// Timing lines on stderr are for measuring, not for everyday use.
inline bool timingEnabled() {
    static const bool on = qEnvironmentVariableIsSet("NIRI_SNIP_TIMING");
    return on;
}

// A tiny stand-in for translation files: Chinese text when the system language is Chinese,
// English otherwise.
inline QString i18n(const char *chinese, const char *english) {
    static const bool zh = QLocale::system().language() == QLocale::Chinese;
    return QString::fromUtf8(zh ? chinese : english);
}

// Desktop notification through notify-send (a missing program is not an error worth reporting).
inline void notify(const QString &title, const QString &body = {}) {
    QStringList args{"-a", "niri-snip", title};
    if (!body.isEmpty())
        args << body;
    QProcess::startDetached("notify-send", args);
}
