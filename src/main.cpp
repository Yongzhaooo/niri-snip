// niri-snipd: resident screenshot and pin daemon for Niri (other compositors that offer
// wlr-screencopy and wlr-layer-shell may work). It stays in memory so that a key press only has to
// copy the screen and show a window. The niri-snip client sends it one-line commands.
#include "capture.h"
#include "pins.h"
#include "selection.h"
#include "theme.h"
#include "util.h"
#include <KSystemClipboard>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QLocalServer>
#include <QLocalSocket>

// Pin the picture on the clipboard: our own last copy without decoding, else whatever another
// program put there.
static void pinClipboard(Selection &selection, Pins &pins, qint64 at) {
    auto mime = KSystemClipboard::instance()->mimeData(QClipboard::Clipboard);
    if (mime && mime == selection.lastMime)
        return pins.add(selection.lastCopy, selection.lastCopyAt, at);
    QImage image;
    if (mime && mime->hasFormat("image/png"))
        image.loadFromData(mime->data("image/png"));
    else if (mime && mime->hasImage())
        image = qvariant_cast<QImage>(mime->imageData());
    if (image.isNull())
        return notify(i18n("剪贴板里没有图片", "No picture on the clipboard"),
                      i18n("先截图并复制，再贴图", "Copy a screenshot or a picture first"));
    image = image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    image.setDevicePixelRatio(1);
    // A copy of our own, re-read through another program: put it back where it was taken.
    const bool ours =
        image.size() == selection.lastCopy.size() && image.convertToFormat(QImage::Format_RGB32) == selection.lastCopy;
    pins.add(image, ours ? std::optional(selection.lastCopyAt) : std::nullopt, at);
}

static void pinFile(Pins &pins, const QString &path, qint64 at) {
    QImage image(path);
    if (image.isNull())
        return notify(i18n("无法读取图片", "Cannot read the picture"), path);
    image = image.convertToFormat(image.hasAlphaChannel() ? QImage::Format_ARGB32_Premultiplied : QImage::Format_RGB32);
    image.setDevicePixelRatio(1);
    pins.add(image, std::nullopt, at);
}

int main(int argc, char **argv) {
    // The host-portal warning is harmless here and would fill the log of a resident program.
    QLoggingCategory::setFilterRules("qt.qpa.services=false");
    qputenv("QT_QPA_PLATFORM", "wayland");
    QGuiApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    app.setDesktopFileName("niri-snipd");

    Capture capture;
    if (!capture.init())
        qFatal("this compositor does not offer screen copying (wlr-screencopy)");

    QLocalServer server;
    const QString name =
        qEnvironmentVariable("XDG_RUNTIME_DIR") + "/niri-snipd-" + qEnvironmentVariable("WAYLAND_DISPLAY");
    {
        QLocalSocket probe;
        probe.connectToServer(name);
        if (probe.waitForConnected(100))
            return 0; // already running: the second copy just exits
    }
    QLocalServer::removeServer(name);
    server.setSocketOptions(QLocalServer::UserAccessOption);
    if (!server.listen(name))
        qFatal("cannot listen on %s", qPrintable(name));

    Theme theme;
    theme.reload(true);
    Pins pins(theme);
    Selection selection(capture, pins, theme);
    QFileSystemWatcher themeWatcher;
    const QString themeFile = Theme::themePath();
    if (!themeFile.isEmpty()) {
        const QString themeDir = QFileInfo(themeFile).absolutePath();
        if (QFileInfo::exists(themeDir)) {
            themeWatcher.addPath(themeDir);
        }
        if (QFileInfo::exists(themeFile)) {
            themeWatcher.addPath(themeFile);
        }
        auto refreshTheme = [&] {
            if (!themeWatcher.files().contains(themeFile) && QFileInfo::exists(themeFile)) {
                themeWatcher.addPath(themeFile);
            }
            if (theme.reload()) {
                pins.repaintAllPins();
            }
        };
        QObject::connect(&themeWatcher, &QFileSystemWatcher::directoryChanged, refreshTheme);
        QObject::connect(&themeWatcher, &QFileSystemWatcher::fileChanged, refreshTheme);
    }
    KSystemClipboard::instance();
    // The first capture allocates the buffer and tells the real scale, so the first key press is
    // as fast as the later ones.
    const QImage first = capture.grab(app.primaryScreen()->name());
    if (!first.isNull()) {
        pins.captureRatio = qreal(first.width()) / app.primaryScreen()->geometry().width();
        selection.prepare(qRound(pins.captureRatio * 120) / 120.);
    }

    // One command per line: "<verb> <microseconds on the client's clock> [argument]".
    auto run = [&](const QByteArray &line) {
        const QByteArray text = line.trimmed();
        const auto words = text.split(' ');
        const qint64 at = words.size() > 1 ? words[1].toLongLong() : nowUs();
        const QByteArray &verb = words[0];
        if (verb == "snip")
            return selection.open(at);
        if (verb == "cancel") {
            if (selection.isVisible())
                selection.finish("cancel");
            return;
        }
        if (verb == "unpin")
            return pins.clear();
        if (verb != "pin")
            return;
        if (words.size() > 2) // the rest of the line is the path, spaces included
            return pinFile(pins, QString::fromUtf8(text.mid(verb.size() + words[1].size() + 2)), at);
        if (selection.isVisible())
            return selection.finish("pin", at);
        pinClipboard(selection, pins, at);
    };
    QObject::connect(&server, &QLocalServer::newConnection, [&] {
        while (auto client = server.nextPendingConnection()) {
            QObject::connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
            auto readLines = [client, run] {
                while (client->canReadLine())
                    run(client->readLine());
            };
            QObject::connect(client, &QLocalSocket::readyRead, client, readLines);
            readLines();
        }
    });
    return app.exec();
}
