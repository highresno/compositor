#include "app/Brand.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace pe {

const Brand& Brand::current() {
    static const Brand brand = [] {
        Brand b;
        b.displayName = QStringLiteral("Photo Editor");
        b.untitledDocument = QStringLiteral("Untitled");
        b.settingsKey = QStringLiteral("PhotoEditor");
        QFile file(QStringLiteral(":/brand/brand.json"));
        if (!file.open(QIODevice::ReadOnly)) return b;
        const QJsonObject json = QJsonDocument::fromJson(file.readAll()).object();
        b.displayName = json.value(QStringLiteral("displayName")).toString(b.displayName);
        b.organization = json.value(QStringLiteral("organization")).toString(b.organization);
        b.untitledDocument = json.value(QStringLiteral("untitledDocument")).toString(b.untitledDocument);
        b.settingsKey = json.value(QStringLiteral("settingsKey")).toString(b.settingsKey);
        b.repository = json.value(QStringLiteral("repository")).toString();
        for (const QJsonValue& value : json.value(QStringLiteral("updateChannels")).toArray()) {
            const QJsonObject channel = value.toObject();
            UpdateChannel c{channel.value(QStringLiteral("id")).toString(), channel.value(QStringLiteral("name")).toString(),
                            channel.value(QStringLiteral("branch")).toString(), channel.value(QStringLiteral("description")).toString(),
                            channel.value(QStringLiteral("feed")).toString()};
            if (c.id.isEmpty()) continue;
            if (c.name.isEmpty()) c.name = c.id;
            b.updateChannels.append(c);
        }
        if (b.updateChannels.isEmpty())
            b.updateChannels.append({QStringLiteral("stable"), QStringLiteral("Stable"), QStringLiteral("main"), QString(),
                                     json.value(QStringLiteral("updateFeed")).toString()});
        return b;
    }();
    return brand;
}

QIcon Brand::appIcon() {
    QIcon icon;
    const QDir dir(QStringLiteral(":/brand/icon/png"));
    for (const QString& name : dir.entryList({QStringLiteral("*.png")}, QDir::Files)) icon.addFile(dir.filePath(name));
    return icon;
}

} // namespace pe
