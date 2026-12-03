#include "icons/SvgIconProvider.h"

#include "theme/Theme.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QSvgRenderer>
#include <QtDebug>

namespace pe {

SvgIconProvider::SvgIconProvider(QString folder) : folder_(std::move(folder)) {
    QFile file(folder_ + QStringLiteral("/map.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Icon set has no map.json:" << folder_;
        return;
    }
    const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
    strokeWidth_ = json.value(QStringLiteral("strokeWidth")).toVariant().toString();
    const QJsonObject icons = json.value(QStringLiteral("icons")).toObject();
    for (auto it = icons.begin(); it != icons.end(); ++it) files_.insert(it.key(), it.value().toString());
}

namespace {

QPixmap render(const QByteArray& svg, const QColor& color, int size, qreal dpr) {
    QByteArray tinted = svg;
    tinted.replace("currentColor", color.name(QColor::HexRgb).toLatin1());
    QSvgRenderer renderer(tinted);
    QPixmap pixmap(QSize(size, size) * dpr);
    pixmap.setDevicePixelRatio(dpr);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setOpacity(color.alphaF());
    renderer.render(&painter, QRectF(0, 0, size, size));
    return pixmap;
}

} // namespace

QIcon SvgIconProvider::icon(Icon icon) const {
    const int key = int(icon);
    if (const auto cached = cache_.constFind(key); cached != cache_.constEnd()) return *cached;

    const QString name = iconName(icon);
    const QString fileName = files_.value(name);
    QFile file(folder_ + u'/' + fileName);
    if (fileName.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        qWarning() << "No artwork for icon" << name << "in" << folder_;
        cache_.insert(key, QIcon());
        return {};
    }
    QByteArray svg = file.readAll();
    if (!strokeWidth_.isEmpty()) {
        static const QByteArray attribute = "stroke-width=\"2\"";
        svg.replace(attribute, "stroke-width=\"" + strokeWidth_.toLatin1() + '"');
    }

    const QColor normal = Theme::color(QStringLiteral("color.ink"));
    const QColor disabled = Theme::color(QStringLiteral("color.ink.disabled"));
    QIcon result;
    // Rendered at the sizes the interface uses, at 1x and 2x, so icons stay sharp at any Windows scale factor.
    for (const int size : {16, 18, 20, 24}) {
        for (const qreal dpr : {1.0, 1.5, 2.0}) {
            result.addPixmap(render(svg, normal, size, dpr), QIcon::Normal);
            result.addPixmap(render(svg, normal, size, dpr), QIcon::Active);
            result.addPixmap(render(svg, normal, size, dpr), QIcon::Selected);
            result.addPixmap(render(svg, disabled, size, dpr), QIcon::Disabled);
        }
    }
    cache_.insert(key, result);
    return result;
}

} // namespace pe
