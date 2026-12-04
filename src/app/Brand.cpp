#include "app/Brand.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

namespace pe {

const Brand& Brand::current() {
    static const Brand brand = [] {
        Brand b{QStringLiteral("Photo Editor"), QString(), QStringLiteral("Untitled"), QStringLiteral("PhotoEditor")};
        QFile file(QStringLiteral(":/brand/brand.json"));
        if (!file.open(QIODevice::ReadOnly)) return b;
        const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        b.displayName = json.value(QStringLiteral("displayName")).toString(b.displayName);
        b.organization = json.value(QStringLiteral("organization")).toString(b.organization);
        b.untitledDocument = json.value(QStringLiteral("untitledDocument")).toString(b.untitledDocument);
        b.settingsKey = json.value(QStringLiteral("settingsKey")).toString(b.settingsKey);
        b.updateFeed = json.value(QStringLiteral("updateFeed")).toString();
        return b;
    }();
    return brand;
}

} // namespace pe
