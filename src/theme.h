// Optional JSON color palette loaded from NIRI_SNIP_THEME (shell-agnostic).
// When unset or unreadable, the built-in colors are used with no file I/O.
#pragma once
#include "util.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtGui>
#include <initializer_list>

struct Theme {
    QColor accent{0x3b, 0x82, 0xf6};       // selection border & resize handle fill
    QColor handleStroke{Qt::white};        // resize handle ring stroke
    QColor barBg{0xfb, 0xf1, 0xc7};        // toolbar background
    QColor barBorder{0xbd, 0xae, 0x93};    // toolbar border
    QColor barHover{0xeb, 0xdb, 0xb2};     // hovered button background
    QColor barFg{0x23, 0x26, 0x29};        // toolbar icon ink
    QColor barHoverFg{0x23, 0x26, 0x29};   // hovered icon ink
    QColor tagBg{0x20, 0x20, 0x20, 0xcc};  // dimension & tooltip pill background
    QColor tagFg{Qt::white};               // dimension & tooltip pill text
    QColor pinBorder{0xd6, 0x5d, 0x0e};    // pinned picture border

    QDateTime cachedMtime;
    qint64 cachedSize = -1;

    static QString themePath() {
        const QString path = qEnvironmentVariable("NIRI_SNIP_THEME");
        if (path.isEmpty()) {
            return {};
        }
        if (path.startsWith("~/")) {
            return QDir::homePath() + path.mid(1);
        }
        return path;
    }

    static QColor parseColor(const QString &hex, int alpha) {
        if (hex.isEmpty()) {
            return {};
        }
        QColor color = QColor::fromString(hex);
        if (!color.isValid()) {
            return {};
        }
        // Keep explicit alpha (#aarrggbb / #rgba) when the palette file supplies it.
        const bool hasExplicitAlpha = hex.startsWith('#') && (hex.size() == 5 || hex.size() == 9);
        if (alpha >= 0 && !hasExplicitAlpha) {
            color.setAlpha(alpha);
        }
        return color;
    }

    static QColor readColor(const QJsonObject &obj, const char *key, const QString &mode, int alpha) {
        const QJsonValue val = obj.value(key);
        if (val.isString()) {
            return parseColor(val.toString(), alpha);
        }
        if (val.isObject()) {
            const QJsonObject nested = val.toObject();
            if (nested.value(mode).isString()) {
                return parseColor(nested.value(mode).toString(), alpha);
            }
            if (nested.value("default").isString()) {
                return parseColor(nested.value("default").toString(), alpha);
            }
        }
        return {};
    }

    static QColor pick(const QJsonObject &pal, const QJsonObject &root, std::initializer_list<const char *> keys,
                       const QString &mode, const QColor &fallback, int alpha = -1) {
        // Check explicit keys at the root first, then palette tokens (Material You / Matugen / Noctalia).
        for (const char *key : keys) {
            if (const QColor c = readColor(root, key, mode, alpha); c.isValid()) {
                return c;
            }
        }
        for (const char *key : keys) {
            if (const QColor c = readColor(pal, key, mode, alpha); c.isValid()) {
                return c;
            }
        }
        return fallback;
    }

    bool reload(bool force = false) {
        const QString path = themePath();
        if (path.isEmpty()) {
            return false;
        }
        const QFileInfo info(path);
        if (!info.exists()) {
            return false;
        }
        const QDateTime mtime = info.lastModified();
        const qint64 size = info.size();
        if (!force && mtime == cachedMtime && size == cachedSize) {
            return false;
        }

        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }
        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) {
            return false;
        }

        cachedMtime = mtime;
        cachedSize = size;

        const QJsonObject root = doc.object();
        const QString mode = root.value("mode").toString("dark");
        QJsonObject pal = root;
        if (root.value("colors").isObject()) {
            const QJsonObject colors = root.value("colors").toObject();
            pal = colors.value(mode).isObject() ? colors.value(mode).toObject() : colors;
        }

        const Theme defaults;
        const QColor newAccent = pick(pal, root, {"accent", "primary", "mPrimary"}, mode, defaults.accent);
        const QColor newHandleStroke =
            pick(pal, root, {"handle_stroke", "surface", "mSurface"}, mode, defaults.handleStroke);
        const QColor newBarBg =
            pick(pal, root, {"bar_bg", "surface_container_high", "surface_container", "mSurfaceVariant", "surface",
                             "mSurface"},
                 mode, defaults.barBg, 242);
        const QColor newBarBorder =
            pick(pal, root, {"bar_border", "outline_variant", "outline", "mOutline"}, mode, defaults.barBorder);
        const QColor newBarHover =
            pick(pal, root, {"bar_hover", "primary_container", "mPrimaryContainer", "surface_container_highest"}, mode,
                 defaults.barHover);
        const QColor newBarFg = pick(pal, root, {"bar_fg", "on_surface", "mOnSurface"}, mode, defaults.barFg);
        const QColor newBarHoverFg =
            pick(pal, root, {"bar_hover_fg", "on_primary_container", "mOnPrimaryContainer", "on_surface", "mOnSurface"},
                 mode, defaults.barHoverFg);
        const QColor newTagBg =
            pick(pal, root, {"tag_bg", "surface_container", "surface", "mSurface"}, mode, defaults.tagBg, 225);
        const QColor newTagFg = pick(pal, root, {"tag_fg", "on_surface", "mOnSurface"}, mode, defaults.tagFg);
        const QColor newPinBorder =
            pick(pal, root, {"pin_border", "primary", "mPrimary", "accent"}, mode, defaults.pinBorder);

        const bool changed = newAccent != accent || newHandleStroke != handleStroke || newBarBg != barBg ||
                             newBarBorder != barBorder || newBarHover != barHover || newBarFg != barFg ||
                             newBarHoverFg != barHoverFg || newTagBg != tagBg || newTagFg != tagFg ||
                             newPinBorder != pinBorder;

        accent = newAccent;
        handleStroke = newHandleStroke;
        barBg = newBarBg;
        barBorder = newBarBorder;
        barHover = newBarHover;
        barFg = newBarFg;
        barHoverFg = newBarHoverFg;
        tagBg = newTagBg;
        tagFg = newTagFg;
        pinBorder = newPinBorder;

        if (timingEnabled()) {
            qInfo("theme: loaded %s (%s, accent=%s)", qPrintable(path), qPrintable(mode), qPrintable(accent.name()));
        }
        return changed || force;
    }
};
