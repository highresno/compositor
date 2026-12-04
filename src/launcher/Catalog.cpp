#include "launcher/Catalog.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QVersionNumber>

#include <algorithm>

namespace pe::launcher {

QString lineId(Line line) {
    switch (line) {
    case Line::Stable: return QStringLiteral("stable");
    case Line::Experimental: return QStringLiteral("experimental");
    case Line::PullRequest: return QStringLiteral("pr");
    }
    return {};
}

Line lineFromId(const QString& id) {
    if (id == QLatin1String("experimental")) return Line::Experimental;
    if (id == QLatin1String("pr")) return Line::PullRequest;
    return Line::Stable;
}

QString Build::heading() const {
    switch (line) {
    case Line::Stable: return QStringLiteral("Stable");
    case Line::Experimental: return QStringLiteral("Experimental");
    case Line::PullRequest:
        return title.isEmpty() ? QStringLiteral("#%1").arg(pullRequest) : QStringLiteral("#%1 %2").arg(pullRequest).arg(title);
    }
    return {};
}

QJsonObject Build::toJson() const {
    QJsonObject json{{QStringLiteral("id"), id},
                     {QStringLiteral("line"), lineId(line)},
                     {QStringLiteral("version"), version},
                     {QStringLiteral("shownVersion"), shownVersion},
                     {QStringLiteral("notes"), QJsonArray::fromStringList(notes)},
                     {QStringLiteral("published"), published.toString(Qt::ISODate)},
                     {QStringLiteral("page"), page.toString()},
                     {QStringLiteral("download"), download.toString()},
                     {QStringLiteral("archiveName"), archiveName},
                     {QStringLiteral("size"), double(size)},
                     {QStringLiteral("sha256"), QString::fromLatin1(sha256)}};
    if (pullRequest) json.insert(QStringLiteral("pullRequest"), pullRequest);
    if (!title.isEmpty()) json.insert(QStringLiteral("title"), title);
    if (!branch.isEmpty()) json.insert(QStringLiteral("branch"), branch);
    return json;
}

Build Build::fromJson(const QJsonObject& json) {
    Build b;
    b.id = json.value(QStringLiteral("id")).toString();
    b.line = lineFromId(json.value(QStringLiteral("line")).toString());
    b.pullRequest = json.value(QStringLiteral("pullRequest")).toInt();
    b.title = json.value(QStringLiteral("title")).toString();
    b.branch = json.value(QStringLiteral("branch")).toString();
    b.version = json.value(QStringLiteral("version")).toString();
    b.shownVersion = json.value(QStringLiteral("shownVersion")).toString(b.version);
    for (const QJsonValue& line : json.value(QStringLiteral("notes")).toArray()) b.notes.append(line.toString());
    b.published = QDateTime::fromString(json.value(QStringLiteral("published")).toString(), Qt::ISODate);
    b.page = QUrl(json.value(QStringLiteral("page")).toString());
    b.download = QUrl(json.value(QStringLiteral("download")).toString());
    b.archiveName = json.value(QStringLiteral("archiveName")).toString();
    b.size = qint64(json.value(QStringLiteral("size")).toDouble());
    b.sha256 = json.value(QStringLiteral("sha256")).toString().toLatin1();
    return b;
}

QString Catalog::systemName() {
#if defined(Q_OS_WIN)
    return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("macos");
#else
    return QStringLiteral("linux");
#endif
}

QString Catalog::archiveSuffix(const QString& system) {
    return system == QLatin1String("windows") ? QStringLiteral("-windows.zip") : QStringLiteral("-%1.tar.gz").arg(system);
}

QStringList Catalog::notesFromBody(const QString& body) {
    QString text = body;
    static const QRegularExpression comment(QStringLiteral("<!--.*?-->"), QRegularExpression::DotMatchesEverythingOption);
    text.remove(comment);
    static const QRegularExpression mark(QStringLiteral("^\\s*(?:[-*+]|\\d+\\.)\\s+"));
    QStringList notes;
    for (QString line : text.split(QLatin1Char('\n'))) {
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) continue;
        line.remove(mark);
        line = line.trimmed();
        if (!line.isEmpty()) notes.append(line);
    }
    return notes;
}

bool Catalog::newer(const QString& a, const QString& b) {
    return QVersionNumber::compare(QVersionNumber::fromString(a), QVersionNumber::fromString(b)) > 0;
}

bool Catalog::sameLine(const Build& a, const Build& b) {
    return a.line == b.line && (a.line != Line::PullRequest || a.pullRequest == b.pullRequest);
}

namespace {

std::optional<Build> fromRelease(const QJsonObject& release, const QString& system) {
    if (release.value(QStringLiteral("draft")).toBool()) return std::nullopt;
    const QString tag = release.value(QStringLiteral("tag_name")).toString();
    Build b;
    static const QRegularExpression prTag(QStringLiteral("^pr-(\\d+)$"));
    if (tag.startsWith(QLatin1String("experimental-"))) {
        b.line = Line::Experimental;
        b.version = tag.mid(13);
    } else if (const auto match = prTag.match(tag); match.hasMatch()) {
        b.line = Line::PullRequest;
        b.pullRequest = match.captured(1).toInt();
    } else if (tag.size() > 1 && tag.startsWith(QLatin1Char('v')) && tag.at(1).isDigit()) {
        b.line = Line::Stable;
        b.version = tag.mid(1);
    } else {
        return std::nullopt; // The launcher's own release, or something else.
    }

    // The archive for this system; a release with only an installer can't be kept side by side.
    // The archive is named <App>-<version>-<system>…: its version is the build's.
    const QString suffix = Catalog::archiveSuffix(system);
    static const QRegularExpression versioned(QStringLiteral("-(\\d+(?:\\.\\d+)+)-[a-z]+"));
    QJsonObject asset;
    for (const QJsonValue& value : release.value(QStringLiteral("assets")).toArray()) {
        const QString name = value.toObject().value(QStringLiteral("name")).toString();
        if (name.endsWith(suffix, Qt::CaseInsensitive) && versioned.match(name).hasMatch()) {
            asset = value.toObject();
            break;
        }
    }
    if (asset.isEmpty()) return std::nullopt;
    b.archiveName = asset.value(QStringLiteral("name")).toString();
    b.download = QUrl(asset.value(QStringLiteral("browser_download_url")).toString());
    b.size = qint64(asset.value(QStringLiteral("size")).toDouble());
    const QString digest = asset.value(QStringLiteral("digest")).toString();
    if (digest.startsWith(QLatin1String("sha256:"))) b.sha256 = digest.mid(7).toLower().toLatin1();
    if (const auto match = versioned.match(b.archiveName); match.hasMatch()) b.version = match.captured(1);

    const QString body = release.value(QStringLiteral("body")).toString();
    // CI notes a pull request build's details in a comment: <!-- launcher {"pr":7,"branch":"…","title":"…"} -->
    static const QRegularExpression meta(QStringLiteral("<!--\\s*launcher\\s+(\\{.*?\\})\\s*-->"),
                                         QRegularExpression::DotMatchesEverythingOption);
    if (const auto match = meta.match(body); match.hasMatch()) {
        const QJsonObject json = QJsonDocument::fromJson(match.captured(1).toUtf8()).object();
        b.branch = json.value(QStringLiteral("branch")).toString();
        b.title = json.value(QStringLiteral("title")).toString();
    }
    if (b.line == Line::PullRequest && b.title.isEmpty()) {
        // The release's name, "PR #7: Title", without its number.
        static const QRegularExpression prName(QStringLiteral("^PR #\\d+:?\\s*"));
        b.title = release.value(QStringLiteral("name")).toString().remove(prName);
    }
    if (b.branch.isEmpty() && b.line != Line::PullRequest)
        b.branch = b.line == Line::Stable ? QStringLiteral("main") : QStringLiteral("experimental");

    b.shownVersion = release.value(QStringLiteral("name")).toString();
    if (b.line == Line::PullRequest || b.shownVersion.isEmpty()) b.shownVersion = b.version;
    b.notes = Catalog::notesFromBody(body);
    b.published = QDateTime::fromString(release.value(QStringLiteral("published_at")).toString(), Qt::ISODate);
    b.page = QUrl(release.value(QStringLiteral("html_url")).toString());
    b.id = b.line == Line::PullRequest ? QStringLiteral("pr-%1-%2").arg(b.pullRequest).arg(b.version)
                                       : QStringLiteral("%1-%2").arg(lineId(b.line), b.version);
    return b;
}

} // namespace

QList<Build> Catalog::parse(const QByteArray& json, const QString& system) {
    const QJsonDocument document = QJsonDocument::fromJson(json);
    QJsonArray releases = document.array();
    if (document.isObject()) releases.append(document.object());
    QList<Build> builds;
    for (const QJsonValue& value : releases)
        if (std::optional<Build> build = fromRelease(value.toObject(), system)) {
            const bool known = std::any_of(builds.cbegin(), builds.cend(), [&](const Build& b) { return b.id == build->id; });
            if (!known) builds.append(*build);
        }
    std::stable_sort(builds.begin(), builds.end(), [](const Build& a, const Build& b) {
        if (a.line != b.line) return a.line < b.line;
        if (a.line == Line::PullRequest && a.pullRequest != b.pullRequest) return a.pullRequest > b.pullRequest;
        return newer(a.version, b.version);
    });
    return builds;
}

QList<Build> Catalog::newestOfEach(const QList<Build>& builds) {
    QList<Build> newest;
    for (const Build& build : builds) {
        auto it = std::find_if(newest.begin(), newest.end(), [&](const Build& b) { return sameLine(b, build); });
        if (it == newest.end()) newest.append(build);
        else if (newer(build.version, it->version)) *it = build;
    }
    return newest;
}

} // namespace pe::launcher
