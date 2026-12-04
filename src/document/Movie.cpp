#include "document/Movie.h"

#include <QFileInfo>
#include <QJsonObject>

#include <algorithm>
#include <cmath>

namespace pe {

namespace {
const QByteArray pathPrefix = QByteArrayLiteral("photoeditor-path:");
const QString movieKey = QStringLiteral("movie");
} // namespace

MovieLink MovieLink::forFile(const QString& path, double duration, double seconds) {
    return {pathPrefix + QFileInfo(path).absoluteFilePath().toUtf8(), duration, seconds};
}

QString MovieLink::path() const {
    if (!bookmark.startsWith(pathPrefix)) return {};
    return QString::fromUtf8(bookmark.mid(pathPrefix.size()));
}

namespace Movie {

std::optional<MovieLink> link(const Layer& layer) {
    const QJsonValue value = layer.extra.value(movieKey);
    if (!value.isObject()) return std::nullopt;
    const QJsonObject object = value.toObject();
    MovieLink result;
    result.bookmark = QByteArray::fromBase64(object.value(QStringLiteral("bookmark")).toString().toLatin1());
    result.duration = object.value(QStringLiteral("duration")).toDouble();
    result.seconds = object.value(QStringLiteral("seconds")).toDouble();
    if (!std::isfinite(result.duration) || result.duration <= 0) return std::nullopt;
    result.seconds = std::clamp(result.seconds, 0.0, result.duration);
    return result;
}

void setLink(Layer& layer, const std::optional<MovieLink>& link) {
    if (!link) {
        layer.extra.remove(movieKey);
        return;
    }
    layer.extra.insert(movieKey, QJsonObject{{QStringLiteral("bookmark"), QString::fromLatin1(link->bookmark.toBase64())},
                                             {QStringLiteral("duration"), link->duration},
                                             {QStringLiteral("seconds"), link->seconds}});
}

bool matches(const QString& path) {
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QLatin1String("mp4") || suffix == QLatin1String("m4v") || suffix == QLatin1String("mov");
}

QStringList filePatterns() { return {QStringLiteral("*.mp4"), QStringLiteral("*.m4v"), QStringLiteral("*.mov")}; }

QString timeText(double seconds) {
    const double clamped = std::max(0.0, seconds);
    const int minutes = int(clamped / 60);
    const double rest = clamped - minutes * 60;
    return QStringLiteral("%1:%2").arg(minutes).arg(rest, 5, 'f', 2, QLatin1Char('0'));
}

} // namespace Movie
} // namespace pe
