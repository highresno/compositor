#include "ui/ExportDialog.h"

#include "document/VectorExport.h"

#include "document/PsdExport.h"

#include "document/Flatten.h"
#include "document/Gif.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/Controls.h"

#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QHBoxLayout>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QActionGroup>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSlider>
#include <QThreadPool>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <array>
#include <cmath>

namespace pe {

namespace {
int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
const std::array<double, 6> zoomSteps = {0.25, 0.5, 1, 2, 4, 8};
} // namespace

// MARK: - Preview

ExportPreview::ExportPreview(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ExportPreview"));
    setFixedSize(token("size.exportAs.previewWidth"), token("size.exportAs.previewHeight"));
    setToolTip(tr("Drag or scroll to move around; double-click switches between Fit and 100%."));
}

void ExportPreview::setImage(const QImage& image, QSize pixelSize) {
    image_ = image;
    pixelSize_ = pixelSize;
    clampOffset();
    update();
}

void ExportPreview::setBusy(bool busy) {
    if (busy_ == busy) return;
    busy_ = busy;
    update();
}

double ExportPreview::shownZoom() const {
    if (zoom_) return *zoom_;
    if (pixelSize_.isEmpty()) return 1;
    // Zoom counts screen pixels; the widget's size is in points.
    const double ratio = devicePixelRatioF();
    return std::min(width() * ratio / pixelSize_.width(), height() * ratio / pixelSize_.height());
}

std::optional<double> ExportPreview::step(double zoom, int direction) {
    if (direction > 0) {
        for (double step : zoomSteps)
            if (step > zoom * 1.001) return step;
    } else {
        for (auto it = zoomSteps.rbegin(); it != zoomSteps.rend(); ++it)
            if (*it < zoom * 0.999) return *it;
    }
    return std::nullopt;
}

void ExportPreview::setZoom(std::optional<double> zoom) {
    if (zoom == zoom_) return;
    zoom_ = zoom;
    clampOffset();
    update();
    emit zoomChanged();
}

void ExportPreview::zoomBy(int direction) {
    if (const auto next = step(shownZoom(), direction)) setZoom(*next);
}

QRectF ExportPreview::imageRect() const {
    if (pixelSize_.isEmpty()) return {};
    const double scale = shownZoom() / devicePixelRatioF();
    const QSizeF size(pixelSize_.width() * scale, pixelSize_.height() * scale);
    if (!zoom_) return QRectF(QPointF((width() - size.width()) / 2, (height() - size.height()) / 2), size);
    const QPointF topLeft(width() / 2.0 - center_.x() * size.width(), height() / 2.0 - center_.y() * size.height());
    // Smaller than the view on an axis: centered there.
    return QRectF(size.width() <= width() ? (width() - size.width()) / 2 : topLeft.x(),
                  size.height() <= height() ? (height() - size.height()) / 2 : topLeft.y(), size.width(), size.height());
}

void ExportPreview::clampOffset() {
    if (pixelSize_.isEmpty() || !zoom_) return;
    const double scale = *zoom_ / devicePixelRatioF();
    const double w = pixelSize_.width() * scale, h = pixelSize_.height() * scale;
    const double halfX = w > 0 ? std::min(0.5, width() / 2.0 / w) : 0.5, halfY = h > 0 ? std::min(0.5, height() / 2.0 / h) : 0.5;
    center_ = QPointF(std::clamp(center_.x(), halfX, 1 - halfX), std::clamp(center_.y(), halfY, 1 - halfY));
}

void ExportPreview::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.fillRect(rect(), Theme::color(QStringLiteral("color.exportAs.previewBackground")));
    const QRectF target = imageRect();
    if (!image_.isNull() && !target.isEmpty()) {
        painter.save();
        painter.setClipRect(target.intersected(QRectF(rect())));
        // The canvas's checkerboard, so transparency shows where it is.
        const int square = token("size.exportAs.checker");
        const QColor base = Theme::color(QStringLiteral("color.checker.base"));
        const QColor alternate = Theme::color(QStringLiteral("color.checker.alternate"));
        painter.fillRect(target, base);
        const QRect area = target.toAlignedRect().intersected(rect());
        for (int y = area.top() - area.top() % square; y < area.bottom(); y += square)
            for (int x = area.left() - area.left() % square; x < area.right(); x += square)
                if (((x / square) + (y / square)) % 2) painter.fillRect(QRect(x, y, square, square), alternate);
        // Nearest neighbor from 100% up, so each pixel and the compression's artifacts show as they are.
        painter.setRenderHint(QPainter::SmoothPixmapTransform, shownZoom() < 1);
        painter.drawImage(target, image_);
        painter.restore();
    }
    if (busy_) {
        const QString text = tr("Updating…");
        QFont font = painter.font();
        painter.setFont(font);
        const QRectF badge = QRectF(0, 0, painter.fontMetrics().horizontalAdvance(text) + 24, painter.fontMetrics().height() + 16)
                                 .translated(width() / 2.0, height() / 2.0)
                                 .translated(-(painter.fontMetrics().horizontalAdvance(text) + 24) / 2.0, -(painter.fontMetrics().height() + 16) / 2.0);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Theme::color(QStringLiteral("color.overlay.labelBackground")));
        painter.drawRoundedRect(badge, 8, 8);
        painter.setPen(Theme::color(QStringLiteral("color.overlay.labelText")));
        painter.drawText(badge, Qt::AlignCenter, text);
    }
}

void ExportPreview::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton || !zoom_) return;
    dragStart_ = event->position();
    dragCenter_ = center_;
    setCursor(Qt::ClosedHandCursor);
}

void ExportPreview::mouseMoveEvent(QMouseEvent* event) {
    if (!dragStart_) {
        setCursor(zoom_ ? Qt::OpenHandCursor : Qt::ArrowCursor);
        return;
    }
    const QRectF shown = imageRect();
    if (shown.isEmpty()) return;
    const QPointF moved = event->position() - *dragStart_;
    center_ = QPointF(dragCenter_.x() - moved.x() / shown.width(), dragCenter_.y() - moved.y() / shown.height());
    clampOffset();
    update();
}

void ExportPreview::mouseReleaseEvent(QMouseEvent*) {
    dragStart_.reset();
    setCursor(zoom_ ? Qt::OpenHandCursor : Qt::ArrowCursor);
}

void ExportPreview::mouseDoubleClickEvent(QMouseEvent*) { setZoom(zoom_ ? std::nullopt : std::optional<double>(1)); }

void ExportPreview::wheelEvent(QWheelEvent* event) {
    if (!zoom_) return;
    const QRectF shown = imageRect();
    if (shown.isEmpty()) return;
    const QPointF delta = event->pixelDelta().isNull() ? QPointF(event->angleDelta()) / 4 : QPointF(event->pixelDelta());
    center_ -= QPointF(delta.x() / shown.width(), delta.y() / shown.height());
    clampOffset();
    update();
}

// MARK: - Dialog

ExportDialog::ExportDialog(const Document& document, ExportFormat format, QWidget* parent)
    : QDialog(parent), document_(document), flattened_(flattenDocument(document)) {
    setObjectName(QStringLiteral("ExportAsDialog"));
    setWindowTitle(tr("Export As"));
    // A format this document can't take (no GIF layer, or nothing brighter than white) falls back to PNG.
    if ((format == ExportFormat::GIF && !canExportGif(document)) || (format == ExportFormat::EXR && !canExportExr(document)))
        format = ExportFormat::PNG;
    settings_.format = format;
    settings_.width = flattened_.width();
    settings_.height = flattened_.height();
    bool ok = false;
    const double quality = QSettings().value(QString::fromLatin1(qualityKey)).toDouble(&ok);
    if (ok && std::isfinite(quality)) settings_.quality = std::clamp(quality, 0.0, 1.0);
    for (int channel = 0; channel < 4; ++channel) settings_.channels.append(ImageExport::defaultChannelSource(channel, document_));

    auto* column = new QVBoxLayout(this);
    const int padding = token("size.exportAs.padding");
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(token("size.exportAs.spacing"));

    auto* header = new QHBoxLayout;
    header->setSpacing(token("size.exportAs.buttonSpacing"));
    auto* title = new QLabel(tr("Export As"), this);
    title->setObjectName(QStringLiteral("DialogTitle"));
    header->addWidget(title);
    header->addStretch(1);
    fit_ = new QPushButton(tr("Fit"), this);
    fit_->setToolTip(tr("Show the whole image (Ctrl+0)"));
    zoomIn_ = new QPushButton(this);
    zoomIn_->setIcon(Icons::get(Icon::ZoomIn));
    zoomIn_->setAccessibleName(tr("Zoom In"));
    zoomOut_ = new QPushButton(this);
    zoomOut_->setIcon(Icons::get(Icon::ZoomOut));
    zoomOut_->setAccessibleName(tr("Zoom Out"));
    for (QPushButton* button : {fit_, zoomIn_, zoomOut_}) {
        button->setFocusPolicy(Qt::NoFocus);
        header->addWidget(button);
    }
    column->addLayout(header);
    preview_ = new ExportPreview(this);
    column->addWidget(preview_);
    connect(fit_, &QPushButton::clicked, preview_, [this] { preview_->setZoom(std::nullopt); });
    connect(zoomIn_, &QPushButton::clicked, preview_, [this] { preview_->zoomBy(1); });
    connect(zoomOut_, &QPushButton::clicked, preview_, [this] { preview_->zoomBy(-1); });
    connect(preview_, &ExportPreview::zoomChanged, this, &ExportDialog::sync);
    // The preview's keys, as on the canvas.
    const auto shortcut = [this](QKeySequence keys, auto slot) {
        auto* action = new QAction(this);
        action->setShortcut(keys);
        connect(action, &QAction::triggered, this, slot);
        addAction(action);
    };
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_0), [this] { preview_->setZoom(std::nullopt); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_1), [this] { preview_->setZoom(1); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_Plus), [this] { preview_->zoomBy(1); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_Equal), [this] { preview_->zoomBy(1); });
    shortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus), [this] { preview_->zoomBy(-1); });

    const int labelWidth = token("size.exportAs.labelWidth");
    const auto row = [&](const QString& name) {
        auto* widget = new QWidget(this);
        auto* layout = new QHBoxLayout(widget);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(token("size.exportAs.buttonSpacing"));
        auto* label = new QLabel(name, widget);
        label->setFixedWidth(labelWidth);
        layout->addWidget(label);
        column->addWidget(widget);
        return std::pair{widget, layout};
    };

    // The everyday formats side by side, JPEG first; the rest in a menu beside them that takes the chosen one's name.
    auto [formatRow, formatLayout] = row(tr("Format"));
    everyday_ = new SegmentedControl({exportFormatName(ExportFormat::JPEG), exportFormatName(ExportFormat::PNG)}, formatRow);
    everyday_->setObjectName(QStringLiteral("ExportFormat"));
    connect(everyday_, &SegmentedControl::picked, this, [this](int index) { setFormat(index == 0 ? ExportFormat::JPEG : ExportFormat::PNG); });
    formatLayout->addWidget(everyday_);
    more_ = new QPushButton(tr("More"), formatRow);
    more_->setObjectName(QStringLiteral("ExportMoreFormats"));
    more_->setToolTip(canExportExr(document_) ? tr("Other formats: TIFF, PDF and GIF, EXR to keep light brighter than white, Channel Pack for game textures, and PSD to keep the layers for Photoshop")
                                              : tr("Other formats: TIFF, PDF and GIF, Channel Pack for game textures, and PSD to keep the layers for Photoshop"));
    auto* moreMenu = new QMenu(more_);
    for (ExportFormat other : exportFormats()) {
        if (other == ExportFormat::JPEG || other == ExportFormat::PNG) continue;
        if (other == ExportFormat::GIF && !canExportGif(document_)) continue;
        if (other == ExportFormat::EXR && !canExportExr(document_)) continue;
        QAction* action = moreMenu->addAction(exportFormatName(other));
        action->setCheckable(true);
        action->setData(int(other));
        connect(action, &QAction::triggered, this, [this, other] { setFormat(other); });
    }
    connect(moreMenu, &QMenu::aboutToShow, this, [this, moreMenu] {
        for (QAction* action : moreMenu->actions()) action->setChecked(action->data().toInt() == int(settings_.format));
    });
    more_->setMenu(moreMenu);
    formatLayout->addWidget(more_);
    formatLayout->addStretch(1);

    auto [sizeRow, sizeLayout] = row(tr("Size"));
    sizeRow_ = sizeRow;
    const auto sizeField = [&](const QString& tip) {
        auto* field = new QLineEdit(sizeRow);
        field->setValidator(new QIntValidator(1, DocumentLimits::maxSide, field));
        field->setAlignment(Qt::AlignRight);
        field->setFixedWidth(token("size.exportAs.sizeField"));
        field->setToolTip(tip);
        return field;
    };
    widthField_ = sizeField(tr("Width in pixels; the height follows, keeping the proportions"));
    widthField_->setObjectName(QStringLiteral("ExportWidth"));
    heightField_ = sizeField(tr("Height in pixels; the width follows, keeping the proportions"));
    heightField_->setObjectName(QStringLiteral("ExportHeight"));
    sizeLayout->addWidget(widthField_);
    auto* times = new QLabel(QStringLiteral("×"), sizeRow);
    times->setObjectName(QStringLiteral("ToolHeaderNote"));
    sizeLayout->addWidget(times);
    sizeLayout->addWidget(heightField_);
    auto* px = new QLabel(tr("px"), sizeRow);
    px->setObjectName(QStringLiteral("ToolHeaderNote"));
    sizeLayout->addWidget(px);
    scaleButton_ = new QPushButton(sizeRow);
    scaleButton_->setObjectName(QStringLiteral("ExportScale"));
    scaleButton_->setToolTip(tr("Scale the export: the document stays as it is"));
    auto* scales = new QMenu(scaleButton_);
    for (int percent : {25, 50, 75, 100, 200})
        connect(scales->addAction(QStringLiteral("%1%").arg(percent)), &QAction::triggered, this, [this, percent] { setScale(percent / 100.0); });
    scaleButton_->setMenu(scales);
    sizeLayout->addWidget(scaleButton_);
    sizeLayout->addStretch(1);
    connect(widthField_, &QLineEdit::textEdited, this, [this](const QString& text) {
        if (const int value = text.toInt(); value > 0) setWidth(value);
    });
    connect(heightField_, &QLineEdit::textEdited, this, [this](const QString& text) {
        if (const int value = text.toInt(); value > 0) setHeight(value);
    });
    connect(widthField_, &QLineEdit::editingFinished, this, &ExportDialog::sync);
    connect(heightField_, &QLineEdit::editingFinished, this, &ExportDialog::sync);

    auto [qualityRow, qualityLayout] = row(tr("Quality"));
    qualityRow_ = qualityRow;
    quality_ = new QSlider(Qt::Horizontal, qualityRow);
    quality_->setObjectName(QStringLiteral("ExportQuality"));
    quality_->setRange(0, 100);
    quality_->setFixedWidth(token("size.exportAs.qualitySlider"));
    qualityLayout->addWidget(quality_);
    qualityLabel_ = new QLabel(qualityRow);
    qualityLabel_->setFixedWidth(token("size.exportAs.qualityLabel"));
    qualityLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    qualityLayout->addWidget(qualityLabel_);
    qualityLayout->addStretch(1);
    connect(quality_, &QSlider::valueChanged, this, [this](int value) {
        if (!syncing_) setQuality(value / 100.0);
    });

    // PNG from 16-bit layers: their full precision, in a file about twice the size.
    auto [depthRow, depthLayout] = row(tr("Depth"));
    depthRow_ = depthRow;
    sixteenBit_ = new QCheckBox(tr("16 bits per channel"), depthRow);
    sixteenBit_->setObjectName(QStringLiteral("ExportSixteenBit"));
    sixteenBit_->setToolTip(tr("Keep the 16-bit layers' full precision, in a file about twice the size"));
    depthLayout->addWidget(sixteenBit_);
    depthLayout->addStretch(1);
    connect(sixteenBit_, &QCheckBox::toggled, this, [this](bool on) {
        if (!syncing_) setSixteenBit(on);
    });

    const QStringList channelNames = {tr("Red"), tr("Green"), tr("Blue"), tr("Alpha")};
    for (int channel = 0; channel < 4; ++channel) {
        auto [channelRow, channelLayout] = row(channelNames[channel]);
        auto* box = new QComboBox(channelRow);
        box->setObjectName(QStringLiteral("ExportChannel%1").arg(channel));
        box->setFixedWidth(token("size.exportAs.channelPicker"));
        box->setToolTip(tr("What fills the %1 channel: a layer or folder read as grayscale, or solid black or white")
                            .arg(channelNames[channel].toLower()));
        box->addItem(tr("Black"), QStringLiteral("black"));
        box->addItem(tr("White"), QStringLiteral("white"));
        box->insertSeparator(2);
        // Top first, as the Layers panel lists them.
        for (qsizetype index = document_.layers.size() - 1; index >= 0; --index) {
            const Layer& layer = document_.layers[index];
            if (layer.hasAdjustment()) continue;
            box->addItem(layer.name, layer.id.toString());
        }
        channelLayout->addWidget(box);
        channelLayout->addStretch(1);
        connect(box, &QComboBox::activated, this, [this, box, channel](int index) {
            const QString value = box->itemData(index).toString();
            setChannel(channel, value == QLatin1String("black")   ? ChannelSource{ChannelSource::Black, {}}
                                : value == QLatin1String("white") ? ChannelSource{ChannelSource::White, {}}
                                                                  : ChannelSource{ChannelSource::Layer, QUuid(value)});
        });
        channelRows_.append(channelRow);
        channels_.append(box);
    }

    // RGB or CMYK: one small menu, as few need CMYK. The profile CMYK goes through is View › CMYK › Profile's, named in the
    // line under the settings; a printer's own can be loaded here too.
    auto [colorRow, colorLayout] = row(tr("Color"));
    colorRow_ = colorRow;
    color_ = new QPushButton(tr("RGB"), colorRow);
    color_->setObjectName(QStringLiteral("ExportColor"));
    color_->setToolTip(tr("CMYK writes a printer's inks through the profile in View › CMYK › Profile"));
    auto* colorMenu = new QMenu(color_);
    QAction* rgbAction = colorMenu->addAction(tr("RGB"));
    QAction* cmykAction = colorMenu->addAction(tr("CMYK"));
    rgbAction->setCheckable(true);
    cmykAction->setCheckable(true);
    auto* colorGroup = new QActionGroup(colorMenu);
    colorGroup->addAction(rgbAction);
    colorGroup->addAction(cmykAction);
    connect(colorMenu, &QMenu::aboutToShow, this, [this, rgbAction, cmykAction] {
        rgbAction->setChecked(!cmyk_);
        cmykAction->setChecked(cmyk_);
    });
    connect(rgbAction, &QAction::triggered, this, [this] { setCmyk(false); });
    connect(cmykAction, &QAction::triggered, this, [this] { setCmyk(true); });
    color_->setMenu(colorMenu);
    colorLayout->addWidget(color_);
    loadProfile_ = new QPushButton(tr("Load Profile…"), colorRow);
    loadProfile_->setToolTip(tr("Use a CMYK ICC profile, such as the one your printer gave you"));
    connect(loadProfile_, &QPushButton::clicked, this, [this] {
        if (loadProfile) setCmykProfile(loadProfile());
    });
    colorLayout->addWidget(loadProfile_);
    colorLayout->addStretch(1);

    auto [pageRow, pageLayout] = row(tr("Page"));
    pageRow_ = pageRow;
    page_ = new QLabel(pageRow);
    page_->setObjectName(QStringLiteral("ToolHeaderNote"));
    pageLayout->addWidget(page_, 1);

    // A Photoshop file: what won't go in as it is here.
    auto [changesRow, changesLayout] = row(tr("Changes"));
    changesRow_ = changesRow;
    changes_ = new QLabel(PsdExport::summary(document_), changesRow);
    changes_->setObjectName(QStringLiteral("ToolHeaderNote"));
    changes_->setWordWrap(true);
    changesLayout->addWidget(changes_, 1);

    // GIF: looping, transparency, and what it holds.
    auto [loopRow, loopLayout] = row(tr("Loop"));
    loopRow_ = loopRow;
    loop_ = new SegmentedControl({tr("Forever"), tr("Once")}, loopRow);
    loop_->setObjectName(QStringLiteral("ExportGifLoop"));
    connect(loop_, &SegmentedControl::picked, this, [this](int index) { setGifLoopsForever(index == 0); });
    loopLayout->addWidget(loop_);
    loopLayout->addStretch(1);
    auto [transparencyRow, transparencyLayout] = row(tr("Transparency"));
    transparencyRow_ = transparencyRow;
    transparency_ = new QCheckBox(tr("Keep transparent areas"), transparencyRow);
    transparency_->setObjectName(QStringLiteral("ExportGifTransparency"));
    transparency_->setToolTip(tr("GIF keeps fully transparent or opaque pixels; soft edges use a 50% threshold."));
    transparencyLayout->addWidget(transparency_);
    transparencyLayout->addStretch(1);
    connect(transparency_, &QCheckBox::toggled, this, [this](bool on) {
        if (!syncing_) setGifKeepsTransparency(on);
    });
    auto [framesRow, framesLayout] = row(tr("Frames"));
    framesRow_ = framesRow;
    auto* frames = new QLabel(gifSummary(document_), framesRow);
    frames->setObjectName(QStringLiteral("ToolHeaderNote"));
    framesLayout->addWidget(frames, 1);

    // JPEG has no transparency, and a PDF's page shows through it, so both fill it with a color.
    auto [backgroundRow, backgroundLayout] = row(tr("Background"));
    backgroundRow_ = backgroundRow;
    background_ = new QToolButton(backgroundRow);
    background_->setObjectName(QStringLiteral("ExportBackground"));
    background_->setToolTip(tr("Color that fills transparent areas"));
    background_->setFixedSize(token("size.exportAs.swatch"), token("size.exportAs.swatch"));
    backgroundLayout->addWidget(background_);
    backgroundLayout->addStretch(1);
    connect(background_, &QToolButton::clicked, this, [this] {
        const QColor picked = QColorDialog::getColor(settings_.background, this, tr("Export Background"));
        if (!picked.isValid() || picked == settings_.background) return;
        settings_.background = picked;
        schedule();
    });

    auto* footer = new QHBoxLayout;
    footer->setSpacing(token("size.exportAs.footerSpacing"));
    summary_ = new QLabel(this);
    summary_->setObjectName(QStringLiteral("ToolHeaderNote"));
    footer->addWidget(summary_);
    footer->addStretch(1);
    fileSize_ = new QLabel(this);
    fileSize_->setObjectName(QStringLiteral("ExportFileSize"));
    footer->addWidget(fileSize_);
    auto* cancel = new QPushButton(tr("Cancel"), this);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    footer->addWidget(cancel);
    export_ = new QPushButton(tr("Export…"), this);
    export_->setObjectName(QStringLiteral("PrimaryButton"));
    export_->setDefault(true);
    connect(export_, &QPushButton::clicked, this, [this] {
        if (!isReady()) return;
        if (settings_.format == ExportFormat::JPEG) QSettings().setValue(QString::fromLatin1(qualityKey), settings_.quality);
        accept();
    });
    footer->addWidget(export_);
    column->addLayout(footer);
    error_ = new QLabel(this);
    error_->setObjectName(QStringLiteral("Warning"));
    error_->setWordWrap(true);
    error_->setVisible(false);
    column->addWidget(error_);

    debounce_.setSingleShot(true);
    debounce_.setInterval(200); // A setting being dragged or typed makes one preview once it rests.
    connect(&debounce_, &QTimer::timeout, this, &ExportDialog::encodeNow);
    connect(&Theme::instance(), &Theme::changed, this, &ExportDialog::sync);
    sync();
    encodeNow(); // The first preview at once.
}

ExportDialog::~ExportDialog() = default;

bool ExportDialog::isReady() const { return resultSettings_ == settings_ && result_.error.isEmpty() && !result_.data.isEmpty(); }

void ExportDialog::setFormat(ExportFormat format) {
    if (settings_.format == format) return sync();
    settings_.format = format;
    schedule();
}

void ExportDialog::setScale(double scale) {
    const QSize size = ImageExport::scaledSize(flattened_.size(), scale);
    if (size == QSize(settings_.width, settings_.height)) return sync();
    settings_.width = size.width();
    settings_.height = size.height();
    schedule();
}

// Both sides follow one, keeping the canvas's proportions, within the export limits.
void ExportDialog::setWidth(int width) { setScale(double(width) / flattened_.width()); }
void ExportDialog::setHeight(int height) { setScale(double(height) / flattened_.height()); }

void ExportDialog::setQuality(double quality) {
    settings_.quality = std::clamp(quality, 0.0, 1.0);
    schedule();
}

void ExportDialog::setSixteenBit(bool on) {
    settings_.sixteenBit = on;
    schedule();
}

void ExportDialog::setGifLoopsForever(bool loops) {
    settings_.gifLoopsForever = loops;
    schedule();
}

void ExportDialog::setGifKeepsTransparency(bool keeps) {
    settings_.gifKeepsTransparency = keeps;
    schedule();
}

void ExportDialog::setChannel(int channel, const ChannelSource& source) {
    if (channel < 0 || channel >= settings_.channels.size()) return;
    settings_.channels[channel] = source;
    schedule();
}

void ExportDialog::setCmyk(bool on) {
    cmyk_ = on;
    schedule();
}

void ExportDialog::setCmykProfile(const std::optional<CmykProfile>& profile) {
    profile_ = profile;
    schedule();
}

void ExportDialog::schedule() {
    settings_.cmyk = cmyk_ && takesCmyk(settings_.format) ? profile_ : std::nullopt;
    sync();
    if (resultSettings_ == settings_) return;
    preview_->setBusy(true);
    debounce_.start();
}

// Encoded away from the interface: only the newest request's result is kept.
void ExportDialog::encodeNow() {
    const int generation = ++generation_;
    const ExportSettings settings = settings_;
    const Document document = document_;
    const QImage flattened = flattened_;
    preview_->setBusy(true);
    sync();
    QPointer<ExportDialog> self(this);
    QThreadPool::globalInstance()->start([self, generation, settings, document, flattened] {
        ExportResult result = ImageExport::encode(document, flattened, settings);
        QMetaObject::invokeMethod(qApp, [self, generation, settings, result] {
            if (self) self->finished(generation, settings, result);
        }, Qt::QueuedConnection);
    });
}

void ExportDialog::finished(int generation, ExportSettings settings, ExportResult result) {
    if (generation != generation_) return; // A newer setting superseded it.
    result_ = std::move(result);
    resultSettings_ = settings;
    preview_->setImage(result_.preview, QSize(settings.width, settings.height));
    if (resultSettings_ == settings_) preview_->setBusy(false);
    sync();
}

void ExportDialog::sync() {
    syncing_ = true;
    const ExportFormat format = settings_.format;
    const bool everyday = format == ExportFormat::JPEG || format == ExportFormat::PNG;
    everyday_->setCurrent(format == ExportFormat::JPEG ? 0 : format == ExportFormat::PNG ? 1 : -1);
    more_->setText(everyday ? tr("More") : exportFormatName(format));
    more_->setProperty("chosen", !everyday);
    more_->style()->unpolish(more_);
    more_->style()->polish(more_);
    if (!widthField_->hasFocus() || widthField_->text().toInt() != settings_.width) {
        if (!widthField_->hasFocus()) widthField_->setText(QString::number(settings_.width));
    }
    if (!heightField_->hasFocus()) heightField_->setText(QString::number(settings_.height));
    // The field being typed in keeps what's typed; the other follows.
    if (widthField_->hasFocus()) heightField_->setText(QString::number(settings_.height));
    if (heightField_->hasFocus()) widthField_->setText(QString::number(settings_.width));
    scaleButton_->setText(QStringLiteral("%1%").arg(qRound(double(settings_.width) / flattened_.width() * 100)));
    qualityRow_->setVisible(format == ExportFormat::JPEG);
    quality_->setValue(qRound(settings_.quality * 100));
    qualityLabel_->setText(QStringLiteral("%1%").arg(qRound(settings_.quality * 100)));
    for (QWidget* channelRow : channelRows_) channelRow->setVisible(format == ExportFormat::ChannelPack);
    for (int channel = 0; channel < channels_.size(); ++channel) {
        const ChannelSource& source = settings_.channels[channel];
        const QString value = source.kind == ChannelSource::Black   ? QStringLiteral("black")
                              : source.kind == ChannelSource::White ? QStringLiteral("white")
                                                                    : source.layer.toString();
        channels_[channel]->setCurrentIndex(std::max(0, channels_[channel]->findData(value)));
    }
    pageRow_->setVisible(format == ExportFormat::PDF);
    // A Photoshop file keeps every layer as it is, at the document's size.
    sizeRow_->setVisible(format != ExportFormat::PSD && format != ExportFormat::EPS);
    changesRow_->setVisible(format == ExportFormat::PSD && !changes_->text().isEmpty());
    const double dpi = document_.resolution > 0 ? document_.resolution : 72;
    const auto inches = [&](int pixels) { return QLocale().toString(std::round(pixels / dpi * 100) / 100, 'g', 6); };
    page_->setText(tr("%1 × %2 in at %3 DPI").arg(inches(settings_.width), inches(settings_.height)).arg(qRound(dpi)));
    const bool inks = cmyk_ && takesCmyk(format);
    colorRow_->setVisible(takesCmyk(format));
    color_->setText(cmyk_ ? tr("CMYK") : tr("RGB"));
    loadProfile_->setVisible(cmyk_);
    backgroundRow_->setVisible(format == ExportFormat::JPEG || format == ExportFormat::PDF || (format == ExportFormat::TIFF && inks) ||
                               (format == ExportFormat::GIF && !settings_.gifKeepsTransparency));
    depthRow_->setVisible(format == ExportFormat::PNG && hasDeepLayers(document_));
    sixteenBit_->setChecked(settings_.sixteenBit);
    const bool gif = format == ExportFormat::GIF;
    loopRow_->setVisible(gif);
    transparencyRow_->setVisible(gif);
    framesRow_->setVisible(gif);
    loop_->setCurrent(settings_.gifLoopsForever ? 0 : 1);
    loop_->setEnabled(std::any_of(document_.layers.cbegin(), document_.layers.cend(), [](const Layer& l) { return Gif::frames(l).size() > 1; }));
    transparency_->setChecked(settings_.gifKeepsTransparency);
    background_->setStyleSheet(QStringLiteral("QToolButton#ExportBackground { background: %1; }").arg(settings_.background.name()));
    summary_->setText(format == ExportFormat::PSD           ? tr("Layers, folders and masks kept · sRGB")
                      : format == ExportFormat::ChannelPack ? tr("Each channel from a layer, read as grayscale · PNG")
                      : format == ExportFormat::GIF         ? tr("Up to 256 colors · sRGB")
                      : format == ExportFormat::EXR         ? tr("Brighter than white kept · Transparency kept")
                      : format == ExportFormat::SVG         ? tr("Paths stay editable · Pixels embedded · Transparency kept")
                      : format == ExportFormat::AI          ? tr("Paths stay editable · PDF-compatible Illustrator file")
                      : format == ExportFormat::EPS         ? tr("Paths stay editable · PostScript 3 · Partly clear pixels become fully clear or solid")
                      : format == ExportFormat::PDF && !inks && VectorExport::hasPaths(document_) ? tr("Paths stay editable · sRGB")
                      : inks ? tr("CMYK – %1").arg(profile_ ? profile_->name : tr("No profile"))
                      : format == ExportFormat::PNG || format == ExportFormat::TIFF ? tr("Transparency kept · sRGB")
                                                                                     : tr("sRGB"));
    const bool ready = isReady();
    if (ready) fileSize_->setText(QLocale().formattedDataSize(result_.data.size(), 1, QLocale::DataSizeSIFormat));
    else fileSize_->setText(result_.error.isEmpty() || resultSettings_ != settings_ ? tr("Updating…") : QString());
    fileSize_->setObjectName(ready ? QStringLiteral("ExportFileSize") : QStringLiteral("ToolHeaderNote"));
    fileSize_->style()->unpolish(fileSize_);
    fileSize_->style()->polish(fileSize_);
    export_->setEnabled(ready && !(inks && !profile_)); // CMYK needs a profile to go through.
    const bool failed = resultSettings_ == settings_ && !result_.error.isEmpty();
    error_->setVisible(failed);
    error_->setText(failed ? result_.error : QString());
    fit_->setEnabled(preview_->zoom().has_value());
    zoomIn_->setEnabled(ExportPreview::step(preview_->shownZoom(), 1).has_value());
    zoomOut_->setEnabled(ExportPreview::step(preview_->shownZoom(), -1).has_value());
    const QString percent = QStringLiteral("%1%").arg(qRound(preview_->shownZoom() * 100));
    zoomIn_->setToolTip(tr("Zoom in (Ctrl++), now %1. At 100% each pixel of the export is one pixel of the screen").arg(percent));
    zoomOut_->setToolTip(tr("Zoom out (Ctrl+-), now %1").arg(percent));
    syncing_ = false;
}

} // namespace pe
