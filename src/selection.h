// The selection overlay: a frozen copy of the screen, a rectangle to drag, and a toolbar.
#pragma once
#include "canvas.h"
#include "capture.h"
#include "icons.h"
#include "pins.h"
#include "theme.h"
#include "util.h"
#include <KSystemClipboard>
#include <QLocalSocket>
#include <thread>

namespace actions {

// Where "save" puts files: NIRI_SNIP_DIR, else <Pictures>/Screenshots.
inline QString saveDir() {
    if (qEnvironmentVariableIsSet("NIRI_SNIP_DIR"))
        return qEnvironmentVariable("NIRI_SNIP_DIR");
    return QStandardPaths::writableLocation(QStandardPaths::PicturesLocation) + "/Screenshots";
}

// Open `path` in an annotation program: NIRI_SNIP_EDITOR (a command line, the path is appended),
// else the first of noctalia, satty, swappy that is installed.
inline void annotate(const QString &path) {
    QStringList command;
    if (qEnvironmentVariableIsSet("NIRI_SNIP_EDITOR")) {
        command = QProcess::splitCommand(qEnvironmentVariable("NIRI_SNIP_EDITOR"));
    } else {
        const QList<QStringList> candidates = {{"noctalia", "msg", "annotate"}, {"satty", "-f"}, {"swappy", "-f"}};
        for (const auto &c : candidates)
            if (!QStandardPaths::findExecutable(c[0]).isEmpty()) {
                command = c;
                break;
            }
    }
    if (command.isEmpty())
        return notify(i18n("无法标注", "Cannot annotate"),
                      i18n("请安装 satty 或 swappy，或设置环境变量 NIRI_SNIP_EDITOR",
                           "Install satty or swappy, or set NIRI_SNIP_EDITOR"));
    const QString program = command.takeFirst();
    QProcess::startDetached(program, command << path);
}

} // namespace actions

class Selection : public Canvas {
    Capture &capture;
    Pins &pins;
    Theme &theme;
    QImage shot; // the frozen screen, device pixels; points into the capture buffer
    QImage dim;  // the same, darkened, drawn outside the selection
    QRect sel;   // the selection, device pixels
    QPoint press;
    QRect selAtPress;
    QString mode; // what a drag is doing: "new", "move", or the edges being resized ("l", "rb", ...)
    int hot = -1; // toolbar button under the pointer
    QHash<int, QImage> icons, hotIcons;
    qreal iconsFor = 0;
    QColor iconsFg, iconsHotFg;

    struct Button {
        const char *action;
        Icon icon;
        const char *tipZh, *tipEn;
    };
    static constexpr Button buttons[5] = {{"edit", Icon::Annotate, "标注（空格）", "Annotate (Space)"},
                                          {"save", Icon::Save, "保存（Ctrl+S）", "Save (Ctrl+S)"},
                                          {"cancel", Icon::Cancel, "取消（Esc）", "Cancel (Esc)"},
                                          {"pin", Icon::Pin, "贴图（Ctrl+T）", "Pin (Ctrl+T)"},
                                          {"copy", Icon::Copy, "复制（回车）", "Copy (Enter)"}};

    bool hasSelection() const { return sel.width() >= 8 && sel.height() >= 8; }
    int px(qreal logical) const { return qRound(logical * ratio()); } // logical units to device pixels

    QRect toolbar() const {
        const int w = px(208), h = px(44);
        int y = sel.bottom() + 1 + px(8); // below the selection, else above, else inside
        if (y + h + px(4) > shot.height())
            y = sel.top() - h - px(8) >= 0 ? sel.top() - h - px(8) : sel.bottom() - h - px(8);
        return {qBound(px(4), sel.right() + 1 - w, shot.width() - w - px(4)), y, w, h};
    }
    QRect buttonRect(int i) const {
        const QRect b = toolbar();
        return {b.x() + px(4 + 40 * i), b.y() + px(4), px(40), px(36)};
    }
    // Everything that is drawn for the current selection, to know what to repaint.
    QRect around() const {
        if (sel.isEmpty())
            return {};
        return sel.adjusted(-px(8), -px(34), px(8), px(8)) | QRect(sel.x(), sel.y(), px(130), px(34)) |
               toolbar().adjusted(-px(40), -px(36), px(40), px(36));
    }
    // What a press at `p` would do.
    QString hitTest(QPoint p) const {
        const int m = px(8);
        if (!hasSelection() || !sel.adjusted(-m, -m, m, m).contains(p))
            return "new";
        QString edges;
        if (qAbs(p.x() - sel.left()) <= m)
            edges = "l";
        else if (qAbs(p.x() - sel.right()) <= m)
            edges = "r";
        if (qAbs(p.y() - sel.top()) <= m)
            edges += "t";
        else if (qAbs(p.y() - sel.bottom()) <= m)
            edges += "b";
        return edges.isEmpty() ? "move" : edges;
    }
    static Qt::CursorShape cursorFor(const QString &hit) {
        return hit == "new"                 ? Qt::CrossCursor
               : hit == "move"              ? Qt::SizeAllCursor
               : hit == "l" || hit == "r"   ? Qt::SizeHorCursor
               : hit == "t" || hit == "b"   ? Qt::SizeVerCursor
               : hit == "lt" || hit == "rb" ? Qt::SizeFDiagCursor
                                            : Qt::SizeBDiagCursor;
    }
    int buttonAt(QPoint p) const {
        if (hasSelection() && mode.isEmpty())
            for (int i = 0; i < 5; ++i)
                if (buttonRect(i).contains(p))
                    return i;
        return -1;
    }
    void setSelection(const QRect &r) {
        const QRect before = around();
        sel = r;
        touch(before | around());
    }
    static void flushDisplay() {
        wl_display_flush(qApp->nativeInterface<QNativeInterface::QWaylandApplication>()->display());
    }

  public:
    qint64 asked = 0, got = 0, captured = 0, painted = 0; // timestamps of the current opening
    QPoint lastCopyAt;                                    // where the last copied picture came from
    QImage lastCopy;                                      // ... and its pixels, to pin without decoding
    QPointer<QMimeData> lastMime;                         // the clipboard data that holds lastCopy

    Selection(Capture &c, Pins &p, Theme &t) : Canvas("niri-snip", false), capture(c), pins(p), theme(t) {
        Layer::get(this)->setKeyboardInteractivity(Layer::KeyboardInteractivityExclusive);
        setTitle("niri-snip");
    }

    void open(qint64 askedAt) {
        if (isVisible())
            return;
        if (theme.reload())
            pins.repaintAllPins();
        asked = askedAt;
        got = nowUs();
        painted = 0;
        sel = {};
        mode.clear();
        hot = -1;
        setCursor(Qt::CrossCursor);
        if (QGuiApplication::screens().size() > 1)
            focusScreen();
        // Map the window first: the compositor sets it up while the screen is being copied,
        // so the two costs overlap instead of adding up.
        show();
        create();
        flushDisplay();
        shot = capture.grab(screen()->name());
        if (shot.isNull()) {
            hide();
            notify(i18n("截图失败", "Screenshot failed"));
            return;
        }
        captured = nowUs();
        darken();
        pins.captureRatio = qreal(shot.width()) / screen()->geometry().width();
    }

    // The dimmed copy is half the brightness of every channel, computed on several threads.
    void darken() {
        if (dim.size() != shot.size())
            dim = QImage(shot.size(), QImage::Format_RGB32);
        const int threads = 8;
        uchar *out = dim.bits();
        std::vector<std::thread> workers;
        for (int k = 0; k < threads; ++k)
            workers.emplace_back([&, k] {
                for (int y = shot.height() * k / threads, end = shot.height() * (k + 1) / threads; y < end; ++y) {
                    auto a = reinterpret_cast<const quint32 *>(shot.constScanLine(y));
                    auto b = reinterpret_cast<quint32 *>(out + y * dim.bytesPerLine());
                    for (int x = 0, w = shot.width(); x < w; ++x)
                        b[x] = ((a[x] >> 1) & 0x7f7f7fu) | 0xff000000u;
                }
            });
        for (auto &w : workers)
            w.join();
    }

    // With several monitors, ask Niri which one is in use (other compositors: first output).
    void focusScreen() {
        const QString niriSocket = qEnvironmentVariable("NIRI_SOCKET");
        if (niriSocket.isEmpty())
            return;
        QLocalSocket q;
        q.connectToServer(niriSocket);
        q.write("\"FocusedOutput\"\n");
        if (!q.waitForReadyRead(50))
            return;
        const auto name = QJsonDocument::fromJson(q.readLine())["Ok"]["FocusedOutput"]["name"].toString();
        for (auto s : QGuiApplication::screens())
            if (s->name() == name) {
                setScreen(s);
                if (!pins.isVisible())
                    pins.setScreen(s);
            }
    }

    void shown() override {
        if (painted)
            return;
        painted = nowUs();
        if (timingEnabled())
            qInfo("snip: visible %.1f ms after the key (signal %.1f, capture %.1f, window %.1f)",
                  (painted - asked) / 1000., (got - asked) / 1000., (captured - got) / 1000.,
                  (painted - captured) / 1000.);
    }

    // Render the icons and warm up the font cache, so the first toolbar is not slower than the next.
    void prepare(qreal r) {
        if (iconsFor == r && iconsFg == theme.barFg && iconsHotFg == theme.barHoverFg)
            return;
        iconsFor = r;
        iconsFg = theme.barFg;
        iconsHotFg = theme.barHoverFg;
        for (int i = 0; i < 5; ++i) {
            icons[i] = renderIcon(buttons[i].icon, qRound(22 * r), theme.barFg);
            hotIcons[i] = renderIcon(buttons[i].icon, qRound(22 * r), theme.barHoverFg);
        }
        QImage t(8, 8, QImage::Format_RGB32);
        QPainter p(&t);
        p.drawText(0, 8, "0123456789 × 标注保存取消贴图复制AnnotateSavePinCopy");
    }

    void draw(QPainter &p, QImage &dst, const QRect &clip) override {
        blit(dst, dim, clip);
        if (sel.isEmpty())
            return;
        if (const QRect in = sel & clip; !in.isEmpty())
            blit(dst, shot, in); // the selection shows the bright pixels
        const qreal u = ratio();
        p.setPen(QPen(theme.accent, 1.5 * u));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(sel));
        p.setPen(QPen(theme.handleStroke, u));
        p.setBrush(theme.accent);
        for (int i = 0; i < 9; ++i)
            if (i != 4)
                p.drawEllipse(QPointF(sel.x() + sel.width() * (i % 3) / 2., sel.y() + sel.height() * (i / 3) / 2.),
                              4 * u, 4 * u);
        QFont font = QGuiApplication::font();
        font.setPixelSize(px(12));
        p.setFont(font);
        auto tag = [&](const QString &text, QPointF at, bool centre) {
            QRectF r(0, 0, p.fontMetrics().horizontalAdvance(text) + 12 * u, 22 * u);
            r.moveTopLeft(at);
            if (centre)
                r.translate(-r.width() / 2, 0);
            p.setPen(Qt::NoPen);
            p.setBrush(theme.tagBg);
            p.drawRoundedRect(r, 4 * u, 4 * u);
            p.setPen(theme.tagFg);
            p.drawText(r, Qt::AlignCenter, text);
        };
        tag(QString("%1 × %2").arg(sel.width()).arg(sel.height()),
            {qreal(sel.x()), sel.y() > px(30) ? sel.y() - 28 * u : sel.y() + 6 * u}, false);
        if (!hasSelection() || !mode.isEmpty())
            return;
        prepare(u);
        const QRect bar = toolbar();
        p.setPen(QPen(theme.barBorder, u));
        p.setBrush(theme.barBg);
        p.drawRoundedRect(bar, 8 * u, 8 * u);
        for (int i = 0; i < 5; ++i) {
            const QRect r = buttonRect(i);
            if (i == hot) {
                p.setPen(Qt::NoPen);
                p.setBrush(theme.barHover);
                p.drawRoundedRect(r, 6 * u, 6 * u);
            }
            const QImage &icon = i == hot ? hotIcons[i] : icons[i];
            p.drawImage(r.center() - icon.rect().center(), icon);
        }
        if (hot >= 0)
            tag(i18n(buttons[hot].tipZh, buttons[hot].tipEn),
                {qreal(buttonRect(hot).center().x()), bar.y() > sel.bottom() ? bar.bottom() + 6 * u : bar.y() - 28 * u},
                true);
    }

    // Carry out an action ("copy", "save", "pin", "edit", "cancel"). `at` is when the key was pressed.
    void finish(const QString &action, qint64 at = 0) {
        if (action != "cancel" && !hasSelection())
            return;
        if (!at)
            at = nowUs();
        const QRect r = sel & shot.rect();
        const QImage part = action == "cancel" ? QImage() : shot.copy(r); // shot is reused by the next capture
        if (action == "pin")
            pins.add(part, r.topLeft(), at);
        hide();
        flushDisplay(); // the overlay must be gone before any slow work starts
        if (action == "copy") {
            lastMime = copyToClipboard(part);
            lastCopy = part;
            lastCopyAt = r.topLeft();
            if (timingEnabled())
                qInfo("copy: done in %.1f ms", (nowUs() - at) / 1000.);
        } else if (action == "save") {
            const QString dir = actions::saveDir();
            QDir().mkpath(dir);
            const QString file = dir + QDateTime::currentDateTime().toString("/yyyy-MM-dd_HH-mm-ss.'png'");
            const bool ok = part.save(file, "PNG");
            notify(ok ? i18n("截图已保存", "Screenshot saved") : i18n("保存失败", "Saving failed"), file);
        } else if (action == "edit") {
            const QString file = qEnvironmentVariable("XDG_RUNTIME_DIR") + "/niri-snip-edit.png";
            part.save(file, "PNG", 90);
            actions::annotate(file);
        }
    }

    static QMimeData *copyToClipboard(const QImage &image) {
        QByteArray png;
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        image.save(&buffer, "PNG", 90); // 90 = light, fast compression
        auto mime = new QMimeData;
        mime->setData("image/png", png);
        KSystemClipboard::instance()->setMimeData(mime, QClipboard::Clipboard);
        return mime;
    }

  protected:
    void keyPressEvent(QKeyEvent *e) override {
        const bool ctrl = e->modifiers() & Qt::ControlModifier;
        switch (e->key()) {
        case Qt::Key_Escape: return finish("cancel");
        case Qt::Key_Return:
        case Qt::Key_Enter: return finish("copy");
        case Qt::Key_Space: return finish("edit");
        case Qt::Key_C:
            if (ctrl)
                finish("copy");
            return;
        case Qt::Key_S:
            if (ctrl)
                finish("save");
            return;
        case Qt::Key_T:
            if (ctrl)
                finish("pin");
            return;
        case Qt::Key_A:
            if (ctrl)
                setSelection(shot.rect());
            return;
        }
    }
    void mousePressEvent(QMouseEvent *e) override {
        const QPoint p = (e->position() * ratio()).toPoint();
        if (e->button() == Qt::RightButton) { // first clears the selection, then closes
            if (hasSelection()) {
                setSelection({});
                setCursor(Qt::CrossCursor);
            } else {
                finish("cancel");
            }
            return;
        }
        if (e->button() != Qt::LeftButton)
            return;
        if (const int i = buttonAt(p); i >= 0)
            return finish(buttons[i].action);
        if (hasSelection() && toolbar().contains(p))
            return;
        const QRect old = around();
        mode = hitTest(p);
        press = p;
        selAtPress = sel;
        if (mode == "new")
            sel = {};
        touch(old);
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        const QPoint raw = (e->position() * ratio()).toPoint();
        const QPoint p(qBound(0, raw.x(), shot.width()), qBound(0, raw.y(), shot.height()));
        if (mode.isEmpty()) { // hovering: highlight a button, show the matching cursor
            const int i = buttonAt(p);
            if (i != hot) {
                hot = i;
                touch(around());
            }
            setCursor(i >= 0                                    ? Qt::PointingHandCursor
                      : hasSelection() && toolbar().contains(p) ? Qt::ArrowCursor
                                                                : cursorFor(hitTest(p)));
            return;
        }
        if (mode == "new")
            return setSelection(QRect(QPoint(qMin(p.x(), press.x()), qMin(p.y(), press.y())),
                                      QSize(qAbs(p.x() - press.x()), qAbs(p.y() - press.y()))));
        const QPoint delta = raw - press;
        if (mode == "move")
            return setSelection(
                QRect(QPoint(qBound(0, selAtPress.x() + delta.x(), shot.width() - selAtPress.width()),
                             qBound(0, selAtPress.y() + delta.y(), shot.height() - selAtPress.height())),
                      selAtPress.size()));
        int left = selAtPress.x(), top = selAtPress.y(), right = left + selAtPress.width(),
            bottom = top + selAtPress.height();
        if (mode.contains('l'))
            left = p.x();
        if (mode.contains('r'))
            right = p.x();
        if (mode.contains('t'))
            top = p.y();
        if (mode.contains('b'))
            bottom = p.y();
        setSelection(QRect(qMin(left, right), qMin(top, bottom), qAbs(right - left), qAbs(bottom - top)));
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton || mode.isEmpty())
            return;
        mode.clear();
        if (!hasSelection())
            sel = {};
        touch(around() | QRect(press, QSize(1, 1)));
    }
    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && hasSelection() && sel.contains((e->position() * ratio()).toPoint()))
            finish("copy");
        else
            mousePressEvent(e);
    }
};
