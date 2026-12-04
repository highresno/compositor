#include "ui/UpdateDialog.h"

#include "app/Brand.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QVBoxLayout>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QStringLiteral("size.") + QString::fromLatin1(key)); }

QLabel* secondary(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("Secondary"));
    label->setWordWrap(true);
    return label;
}

// An icon from the icon set, recolored: the kinds of change each have their own color token.
QPixmap tinted(Icon icon, const QColor& color, int size, qreal dpr) {
    QPixmap pixmap = Icons::get(icon).pixmap(QSize(size, size), dpr);
    if (pixmap.isNull()) return pixmap;
    QPainter painter(&pixmap);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixmap.rect(), color);
    return pixmap;
}

// The font scaled, whether the theme sized it in pixels or points.
QFont scaled(QFont font, qreal factor) {
    if (font.pixelSize() > 0) font.setPixelSize(qRound(font.pixelSize() * factor));
    else font.setPointSizeF(font.pointSizeF() * factor);
    return font;
}

struct KindStyle {
    ReleaseNote::Kind kind;
    QString title;
    Icon icon;
    const char* color;
};

} // namespace

UpdateDialog::UpdateDialog(const UpdateItem& item, const QString& installed, const QString& channel, bool switching,
                           bool installsAutomatically, QWidget* parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("UpdateDialog"));
    setWindowTitle(tr("Software Update"));
    setFixedWidth(token("update.width"));
    const QString name = Brand::current().displayName;
    const int padding = token("settings.padding");

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(padding, padding, padding, padding);
    layout->setSpacing(token("settings.spacing"));

    // The app icon beside what's on offer.
    auto* header = new QHBoxLayout;
    header->setSpacing(token("settings.spacing"));
    auto* icon = new QLabel(this);
    const int iconSize = token("update.appIcon");
    // Whatever icon the app has set for its windows.
    icon->setPixmap(QApplication::windowIcon().pixmap(QSize(iconSize, iconSize), devicePixelRatioF()));
    icon->setFixedSize(iconSize, iconSize);
    icon->setVisible(!QApplication::windowIcon().isNull());
    header->addWidget(icon, 0, Qt::AlignTop);
    auto* about = new QVBoxLayout;
    about->setSpacing(4);
    auto* headline = new QLabel(switching ? tr("Switch to %1 %2?").arg(name, channel) : tr("A new version of %1 is available").arg(name), this);
    headline->setObjectName(QStringLiteral("UpdateHeadline"));
    headline->setWordWrap(true);
    QFont font = scaled(headline->font(), 1.3);
    font.setWeight(QFont::DemiBold);
    headline->setFont(font);
    about->addWidget(headline);
    auto* versions = secondary(tr("%1 %2 · you have %3 · %4 channel").arg(name, item.shownVersion, installed, channel), this);
    versions->setObjectName(QStringLiteral("UpdateVersions"));
    about->addWidget(versions);
    if (item.builds > 1) {
        auto* builds = secondary(tr("Includes the changes from %n builds since yours.", nullptr, item.builds), this);
        builds->setObjectName(QStringLiteral("UpdateBuilds"));
        about->addWidget(builds);
    }
    header->addLayout(about, 1);
    layout->addLayout(header);

    buildNotes(layout, item);

    if (item.notesLink.isValid()) {
        auto* link = new QPushButton(Icons::get(Icon::UpdateNotes), tr("Full release notes"), this);
        link->setObjectName(QStringLiteral("UpdateNotesLink"));
        link->setFlat(true);
        link->setCursor(Qt::PointingHandCursor);
        link->setStyleSheet(QStringLiteral("QPushButton#UpdateNotesLink { background: transparent; color: %1; padding: 0; text-align: left; }")
                                .arg(Theme::color(QStringLiteral("color.accent")).name()));
        connect(link, &QPushButton::clicked, this, [url = item.notesLink] { QDesktopServices::openUrl(url); });
        auto* row = new QHBoxLayout;
        row->addWidget(link);
        row->addStretch(1);
        layout->addLayout(row);
    }

    automatic_ = new QCheckBox(tr("Automatically download and install updates in the future"), this);
    automatic_->setObjectName(QStringLiteral("UpdateAutomatic"));
    automatic_->setChecked(installsAutomatically);
    layout->addWidget(automatic_);

    // Skip on its own at the left, as in the original; Install is the default.
    auto* buttons = new QHBoxLayout;
    auto* skip = new QPushButton(tr("Skip This Version"), this);
    skip->setObjectName(QStringLiteral("UpdateSkip"));
    auto* later = new QPushButton(tr("Remind Me Later"), this);
    later->setObjectName(QStringLiteral("UpdateLater"));
    auto* install = new QPushButton(switching ? tr("Install") : tr("Install Update"), this);
    install->setObjectName(QStringLiteral("PrimaryButton"));
    install->setDefault(true);
    buttons->addWidget(skip);
    buttons->addStretch(1);
    buttons->addWidget(later);
    buttons->addWidget(install);
    layout->addLayout(buttons);
    connect(skip, &QPushButton::clicked, this, [this] { choice_ = Updater::Choice::Skip; accept(); });
    connect(later, &QPushButton::clicked, this, [this] { choice_ = Updater::Choice::Later; reject(); });
    connect(install, &QPushButton::clicked, this, [this] { choice_ = Updater::Choice::Install; accept(); });
    install->setFocus();
}

bool UpdateDialog::installsAutomatically() const { return automatic_ && automatic_->isChecked(); }

void UpdateDialog::buildNotes(QVBoxLayout* layout, const UpdateItem& item) {
    auto* title = new QLabel(tr("What’s new"), this);
    QFont font = title->font();
    font.setWeight(QFont::DemiBold);
    title->setFont(font);
    layout->addWidget(title);

    const QList<ReleaseNote> notes = Updater::releaseNotes(item.changes);
    if (notes.isEmpty()) {
        auto* none = secondary(tr("No details were published for this build."), this);
        none->setObjectName(QStringLiteral("UpdateNoNotes"));
        layout->addWidget(none);
        return;
    }

    // A rounded card with a faint ink wash, as in Settings, scrolling when the list is long.
    auto* card = new QFrame(this);
    card->setObjectName(QStringLiteral("UpdateNotesCard"));
    QColor wash = Theme::color(QStringLiteral("color.ink"));
    wash.setAlphaF(0.04f);
    card->setStyleSheet(QStringLiteral("QFrame#UpdateNotesCard { background: %1; border-radius: %2px; }")
                            .arg(wash.name(QColor::HexArgb))
                            .arg(token("settings.cardRadius")));
    auto* rows = new QVBoxLayout(card);
    const int cardPadding = token("settings.cardPadding");
    rows->setContentsMargins(cardPadding, cardPadding, cardPadding, cardPadding);
    rows->setSpacing(6);

    const QList<KindStyle> kinds = {
        {ReleaseNote::Kind::New, tr("New"), Icon::UpdateNew, "color.update.new"},
        {ReleaseNote::Kind::Improved, tr("Improved"), Icon::UpdateImproved, "color.update.improved"},
        {ReleaseNote::Kind::Fixed, tr("Fixed"), Icon::UpdateFixed, "color.update.fixed"},
    };
    const int collapsed = token("update.collapsed");
    const int noteIcon = token("update.noteIcon");
    // What hides until "Show all": the lines past the first few, and a heading whose lines are all hidden.
    QList<QWidget*> extra;
    int shown = 0;
    for (const KindStyle& kind : kinds) {
        QList<ReleaseNote> ofKind;
        for (const ReleaseNote& note : notes)
            if (note.kind == kind.kind) ofKind.append(note);
        if (ofKind.isEmpty()) continue;
        const QColor color = Theme::color(QString::fromLatin1(kind.color));
        auto* heading = new QWidget(card);
        auto* headingRow = new QHBoxLayout(heading);
        headingRow->setContentsMargins(0, shown > 0 ? 6 : 0, 0, 0);
        headingRow->setSpacing(6);
        auto* glyph = new QLabel(heading);
        glyph->setPixmap(tinted(kind.icon, color, noteIcon, devicePixelRatioF()));
        headingRow->addWidget(glyph);
        auto* label = new QLabel(kind.title, heading);
        QFont bold = label->font();
        bold.setWeight(QFont::DemiBold);
        label->setFont(bold);
        label->setStyleSheet(QStringLiteral("color: %1;").arg(color.name()));
        headingRow->addWidget(label);
        headingRow->addStretch(1);
        rows->addWidget(heading);
        if (shown >= collapsed) extra.append(heading);
        for (const ReleaseNote& note : ofKind) {
            auto* line = new QLabel(QStringLiteral("•  ") + note.text, card);
            line->setObjectName(QStringLiteral("UpdateNote"));
            line->setWordWrap(true);
            line->setTextInteractionFlags(Qt::TextSelectableByMouse);
            line->setContentsMargins(noteIcon + 6, 0, 0, 0);
            rows->addWidget(line);
            if (shown >= collapsed) extra.append(line);
            ++shown;
        }
    }
    rows->addStretch(1);

    auto* area = new QScrollArea(this);
    area->setWidgetResizable(true);
    area->setFrameShape(QFrame::NoFrame);
    area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    area->setWidget(card);
    area->setMaximumHeight(token("update.notesHeight"));
    area->setSizeAdjustPolicy(QAbstractScrollArea::AdjustToContents);
    layout->addWidget(area);

    if (!extra.isEmpty()) {
        for (QWidget* widget : extra) widget->setVisible(false);
        auto* more = new QPushButton(tr("Show all %n changes", nullptr, int(notes.size())), this);
        more->setObjectName(QStringLiteral("UpdateShowAll"));
        more->setFlat(true);
        more->setCursor(Qt::PointingHandCursor);
        more->setStyleSheet(QStringLiteral("QPushButton#UpdateShowAll { background: transparent; color: %1; padding: 0; text-align: left; }")
                                .arg(Theme::color(QStringLiteral("color.accent")).name()));
        connect(more, &QPushButton::clicked, this, [extra, more] {
            for (QWidget* widget : extra) widget->setVisible(true);
            more->hide();
        });
        auto* row = new QHBoxLayout;
        row->addWidget(more);
        row->addStretch(1);
        layout->addLayout(row);
    }
}

} // namespace pe
