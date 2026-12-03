#include "ui/NewCanvasPanel.h"

#include "document/Document.h"
#include "theme/Theme.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <cmath>

namespace pe {

namespace {

struct Preset {
    const char* title;
    int width;
    int height;
};

// Resolutions, screens, then social formats (CanvasPreset in the original).
const QList<QList<Preset>>& presetGroups() {
    static const QList<QList<Preset>> groups = {
        {{"4K", 3840, 2160}, {"1440p", 2560, 1440}, {"1080p", 1920, 1080}},
        {{"iPhone 18 Pro", 1206, 2622}, {"iPhone 18 Pro Max", 1320, 2868}, {"MacBook Pro 14\"", 3024, 1964},
         {"MacBook Pro 16\"", 3456, 2234}, {"Studio Display", 5120, 2880}},
        {{"Instagram Square", 1080, 1080}, {"Instagram Portrait", 1080, 1350}, {"Instagram Story", 1080, 1920},
         {"YouTube Thumb", 1080, 608}},
    };
    return groups;
}

double perInch(NewCanvasPanel::Unit unit) {
    switch (unit) {
    case NewCanvasPanel::Unit::Pixels: return 0;
    case NewCanvasPanel::Unit::Inches: return 1;
    case NewCanvasPanel::Unit::Centimeters: return 2.54;
    case NewCanvasPanel::Unit::Millimeters: return 25.4;
    }
    return 0;
}

QString unitSymbol(NewCanvasPanel::Unit unit) {
    switch (unit) {
    case NewCanvasPanel::Unit::Pixels: return QStringLiteral("px");
    case NewCanvasPanel::Unit::Inches: return QStringLiteral("in");
    case NewCanvasPanel::Unit::Centimeters: return QStringLiteral("cm");
    case NewCanvasPanel::Unit::Millimeters: return QStringLiteral("mm");
    }
    return {};
}

QString unitName(NewCanvasPanel::Unit unit) {
    switch (unit) {
    case NewCanvasPanel::Unit::Pixels: return QObject::tr("Pixels");
    case NewCanvasPanel::Unit::Inches: return QObject::tr("Inches");
    case NewCanvasPanel::Unit::Centimeters: return QObject::tr("Centimeters");
    case NewCanvasPanel::Unit::Millimeters: return QObject::tr("Millimeters");
    }
    return {};
}

QString backgroundName(NewCanvasPanel::Background background) {
    switch (background) {
    case NewCanvasPanel::Background::Transparent: return QObject::tr("Transparent canvas");
    case NewCanvasPanel::Background::White: return QObject::tr("White canvas");
    case NewCanvasPanel::Background::Black: return QObject::tr("Black canvas");
    }
    return {};
}

} // namespace

std::optional<int> NewCanvasPanel::pixels(const QString& input, Unit unit, double resolution) {
    bool ok = false;
    const double value = QString(input).trimmed().replace(u',', u'.').toDouble(&ok);
    if (!ok || !std::isfinite(value) || value <= 0) return std::nullopt;
    const double inch = perInch(unit);
    const double px = inch > 0 ? std::round(value / inch * resolution) : value;
    if (px != std::round(px) || px < 1 || px > DocumentLimits::maxSide) return std::nullopt;
    return int(px);
}

QString NewCanvasPanel::text(int px, Unit unit, double resolution) {
    const double inch = perInch(unit);
    if (inch <= 0) return QString::number(px);
    // Print sizes to two decimals at most, without trailing zeros.
    QString s = QString::number(px / resolution * inch, 'f', 2);
    while (s.contains(u'.') && (s.endsWith(u'0') || s.endsWith(u'.'))) s.chop(1);
    return s;
}

NewCanvasPanel::NewCanvasPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("NewCanvasPanel"));
    setAttribute(Qt::WA_StyledBackground);
    setMaximumWidth(500);

    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(28, 28, 28, 28);
    column->setSpacing(24);

    auto* header = new QHBoxLayout;
    auto* title = new QLabel(tr("New canvas"), this);
    title->setObjectName(QStringLiteral("NewCanvasTitle"));
    header->addWidget(title);
    header->addStretch(1);
    auto* presets = new QPushButton(QStringLiteral("···"), this);
    presets->setObjectName(QStringLiteral("PresetButton"));
    presets->setToolTip(tr("Preset sizes for screens and common formats"));
    presets->setAccessibleName(tr("Preset sizes"));
    auto* menu = new QMenu(presets);
    for (int g = 0; g < presetGroups().size(); ++g) {
        if (g > 0) menu->addSeparator();
        for (const Preset& preset : presetGroups()[g]) {
            const int w = preset.width, h = preset.height;
            menu->addAction(QString::fromUtf8(preset.title), this, [this, w, h] { setPixels(w, h); });
        }
    }
    connect(presets, &QPushButton::clicked, this, [presets, menu] { menu->popup(presets->mapToGlobal(QPoint(0, presets->height()))); });
    header->addWidget(presets);
    column->addLayout(header);

    auto* sizes = new QGridLayout;
    sizes->setHorizontalSpacing(16);
    sizes->setVerticalSpacing(8);
    const auto field = [this](QLineEdit*& edit, QLabel*& unitLabel, const QString& name) {
        auto* box = new QWidget(this);
        box->setObjectName(QStringLiteral("DimensionField"));
        box->setAttribute(Qt::WA_StyledBackground);
        auto* row = new QHBoxLayout(box);
        row->setContentsMargins(12, 12, 12, 12);
        edit = new QLineEdit(box);
        edit->setObjectName(QStringLiteral("DimensionInput"));
        edit->setAccessibleName(name);
        edit->setFrame(false);
        unitLabel = new QLabel(box);
        unitLabel->setObjectName(QStringLiteral("DimensionUnit"));
        row->addWidget(edit, 1);
        row->addWidget(unitLabel);
        connect(edit, &QLineEdit::textChanged, this, &NewCanvasPanel::refresh);
        connect(edit, &QLineEdit::returnPressed, this, [this] { if (create_->isEnabled()) create_->click(); });
        return box;
    };
    auto* widthTitle = new QLabel(tr("Width"), this);
    auto* heightTitle = new QLabel(tr("Height"), this);
    widthTitle->setObjectName(QStringLiteral("FieldTitle"));
    heightTitle->setObjectName(QStringLiteral("FieldTitle"));
    auto* times = new QLabel(QStringLiteral("×"), this);
    times->setObjectName(QStringLiteral("EmptyHint"));
    sizes->addWidget(widthTitle, 0, 0);
    sizes->addWidget(heightTitle, 0, 2);
    sizes->addWidget(field(width_, widthUnit_, tr("Width")), 1, 0);
    sizes->addWidget(times, 1, 1);
    sizes->addWidget(field(height_, heightUnit_, tr("Height")), 1, 2);
    column->addLayout(sizes);

    auto* pills = new QHBoxLayout;
    pills->setSpacing(4);
    backgroundPill_ = pill(tr("Start see-through, or with a white or black Background layer. Click to switch."));
    unitPill_ = pill(tr("Units: pixels, inches, centimeters or millimeters. Click to switch."));
    resolutionPill_ = pill(QString());
    const auto dot = [this] {
        auto* label = new QLabel(QStringLiteral("·"), this);
        label->setObjectName(QStringLiteral("EmptyHint"));
        return label;
    };
    pills->addWidget(backgroundPill_);
    pills->addWidget(dot());
    pills->addWidget(unitPill_);
    pills->addWidget(dot());
    pills->addWidget(resolutionPill_);
    pills->addStretch(1);
    column->addLayout(pills);
    connect(backgroundPill_, &QPushButton::clicked, this, [this] {
        background_ = Background((int(background_) + 1) % 3);
        refresh();
    });
    connect(unitPill_, &QPushButton::clicked, this, [this] {
        // Shows the same canvas in the next unit.
        const auto w = pixels(width_->text(), unit_, resolution_);
        const auto h = pixels(height_->text(), unit_, resolution_);
        unit_ = Unit((int(unit_) + 1) % 4);
        if (w && h) setPixels(*w, *h);
        refresh();
    });
    connect(resolutionPill_, &QPushButton::clicked, this, [this] {
        resolution_ = resolution_ == 300 ? 72 : 300;
        refresh();
    });

    warning_ = new QLabel(this);
    warning_->setObjectName(QStringLiteral("Warning"));
    column->addWidget(warning_);

    auto* buttons = new QHBoxLayout;
    buttons->setSpacing(10);
    auto* open = new QPushButton(tr("Open project"), this);
    auto* import = new QPushButton(tr("Import"), this);
    create_ = new QPushButton(tr("Create canvas"), this);
    create_->setObjectName(QStringLiteral("PrimaryButton"));
    create_->setDefault(true);
    buttons->addWidget(open);
    buttons->addWidget(import);
    buttons->addStretch(1);
    buttons->addWidget(create_);
    column->addLayout(buttons);
    connect(open, &QPushButton::clicked, this, &NewCanvasPanel::openRequested);
    connect(import, &QPushButton::clicked, this, &NewCanvasPanel::importRequested);
    connect(create_, &QPushButton::clicked, this, [this] {
        const auto w = pixels(width_->text(), unit_, resolution_);
        const auto h = pixels(height_->text(), unit_, resolution_);
        if (!w || !h) return;
        QSettings settings;
        settings.setValue(QStringLiteral("newCanvas/width"), *w);
        settings.setValue(QStringLiteral("newCanvas/height"), *h);
        std::optional<QColor> color;
        if (background_ == Background::White) color = QColor(Qt::white);
        if (background_ == Background::Black) color = QColor(Qt::black);
        emit createRequested(*w, *h, resolution_, color);
    });

    QSettings settings;
    setPixels(settings.value(QStringLiteral("newCanvas/width"), 1920).toInt(), settings.value(QStringLiteral("newCanvas/height"), 1080).toInt());
    refresh();
}

QPushButton* NewCanvasPanel::pill(const QString& tooltip) {
    auto* button = new QPushButton(this);
    button->setObjectName(QStringLiteral("CyclePill"));
    button->setToolTip(tooltip);
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    return button;
}

void NewCanvasPanel::setPixels(int w, int h) {
    width_->setText(text(w, unit_, resolution_));
    height_->setText(text(h, unit_, resolution_));
}

void NewCanvasPanel::focusWidth() {
    width_->setFocus();
    width_->selectAll();
}

void NewCanvasPanel::refresh() {
    widthUnit_->setText(unitSymbol(unit_));
    heightUnit_->setText(unitSymbol(unit_));
    backgroundPill_->setText(backgroundName(background_));
    unitPill_->setText(unitName(unit_));
    resolutionPill_->setText(tr("%1 DPI").arg(int(resolution_)));
    const auto w = pixels(width_->text(), unit_, resolution_);
    const auto h = pixels(height_->text(), unit_, resolution_);
    QString help = tr("Resolution: 72 for screens, 300 for print. Click to switch.");
    if (unit_ != Unit::Pixels && w && h) help += tr(" · %1 DPI: %2 × %3 pixels").arg(int(resolution_)).arg(*w).arg(*h);
    resolutionPill_->setToolTip(help);
    const bool valid = w && h;
    create_->setEnabled(valid);
    warning_->setVisible(!valid);
    warning_->setText(unit_ == Unit::Pixels
                          ? tr("Enter whole numbers from 1 to %1 pixels.").arg(QLocale().toString(DocumentLimits::maxSide))
                          : tr("Enter a size up to %1 pixels at this DPI.").arg(QLocale().toString(DocumentLimits::maxSide)));
}

} // namespace pe
