#include "theme/Tokens.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtDebug>

namespace pe {

namespace {

// "#RRGGBB" or "#RRGGBBAA" (alpha last, as in CSS; Qt's own parser puts alpha first).
QColor parseHex(const QString& text) {
    if (text.size() == 9 && text.startsWith(u'#')) {
        bool ok = false;
        const uint value = text.mid(1).toUInt(&ok, 16);
        if (ok) return QColor((value >> 24) & 0xFF, (value >> 16) & 0xFF, (value >> 8) & 0xFF, value & 0xFF);
    }
    return QColor(text);
}

QString cssColor(const QColor& c) {
    return QStringLiteral("rgba(%1, %2, %3, %4)").arg(c.red()).arg(c.green()).arg(c.blue()).arg(c.alpha());
}

} // namespace

Tokens Tokens::load(const QString& path, ThemeMode mode) {
    Tokens tokens;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        qWarning() << "Design tokens not found:" << path;
        return tokens;
    }
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    const QJsonObject primitive = root.value(QStringLiteral("primitive")).toObject();
    const QJsonObject theme = root.value(QStringLiteral("themes")).toObject()
                                  .value(mode == ThemeMode::Dark ? QStringLiteral("dark") : QStringLiteral("light")).toObject();

    for (auto it = theme.begin(); it != theme.end(); ++it) {
        QString value = it.value().toString();
        if (value.startsWith(u'{') && value.endsWith(u'}')) {
            const QString ref = value.mid(1, value.size() - 2);
            if (!primitive.contains(ref)) qWarning() << "Unknown token reference" << ref << "in" << it.key();
            value = primitive.value(ref).toString();
        }
        const QColor color = parseHex(value);
        tokens.colors_.insert(it.key(), color);
        tokens.css_.insert(it.key(), cssColor(color));
    }

    const auto addGroup = [&](const QString& group) {
        const QJsonObject object = root.value(group).toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            const QString key = group + u'.' + it.key();
            tokens.values_.insert(key, it.value().toVariant());
            tokens.css_.insert(key, it.value().isDouble() ? QString::number(it.value().toDouble()) : it.value().toString());
        }
    };
    addGroup(QStringLiteral("size"));
    addGroup(QStringLiteral("font"));
    return tokens;
}

QColor Tokens::color(const QString& key) const {
    const auto it = colors_.constFind(key);
    if (it == colors_.constEnd()) {
        qWarning() << "Missing color token" << key;
        return QColor(Qt::magenta);
    }
    return *it;
}

int Tokens::size(const QString& key) const {
    const auto it = values_.constFind(key);
    if (it == values_.constEnd()) {
        qWarning() << "Missing size token" << key;
        return 0;
    }
    return qRound(it->toDouble());
}

QString Tokens::string(const QString& key) const {
    return values_.value(key).toString();
}

} // namespace pe
