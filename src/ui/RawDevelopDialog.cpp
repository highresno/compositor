#include "ui/RawDevelopDialog.h"

#include "theme/Theme.h"
#include "ui/AdjustmentControls.h"

#include <QApplication>
#include <QCheckBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QThreadPool>
#include <QVBoxLayout>

namespace pe {

namespace {
int token(const char* key) { return int(Theme::size(QString::fromLatin1(key))); }
} // namespace

RawDevelopDialog::RawDevelopDialog(const QString& path, const RawDevelop::Settings& settings, QWidget* parent)
    : QDialog(parent), path_(path), settings_(settings) {
    setObjectName(QStringLiteral("RawDevelopDialog"));
    const QString name = QFileInfo(path).fileName();
    setWindowTitle(tr("Develop “%1”").arg(name));
    auto* column = new QVBoxLayout(this);
    const int padding = token("size.rawDevelop.padding");
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(token("size.rawDevelop.spacing"));

    auto* title = new QLabel(this);
    title->setObjectName(QStringLiteral("DialogTitle"));
    title->setToolTip(name);
    const int width = token("size.rawDevelop.previewWidth");
    title->setText(title->fontMetrics().elidedText(tr("Develop “%1”").arg(name), Qt::ElideRight, width));
    title->setFixedWidth(width);
    column->addWidget(title);

    // The preview, developed at screen size; a note while a newer one is on its way.
    preview_ = new QLabel(this);
    preview_->setObjectName(QStringLiteral("RawDevelopPreview"));
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setFixedSize(width, token("size.rawDevelop.previewHeight"));
    column->addWidget(preview_);
    working_ = new QLabel(tr("Developing…"), preview_);
    working_->setObjectName(QStringLiteral("ToolHeaderNote"));
    working_->adjustSize();
    working_->move(width - working_->width() - token("size.rawDevelop.spacing"), token("size.rawDevelop.spacing"));

    const auto slider = [&](const QString& label, double minimum, double maximum, int decimals, const QString& unit, const char* key) {
        auto* control = new AdjustmentSlider(label, minimum, maximum, decimals, unit, false, this);
        control->setObjectName(QString::fromLatin1(key));
        control->setLabelWidth(token("size.rawDevelop.labelWidth"));
        column->addWidget(control);
        return control;
    };
    using S = RawDevelop::Settings;
    exposure_ = slider(tr("Exposure"), S::exposureMin, S::exposureMax, 2, tr("EV"), "RawExposure");
    temperature_ = slider(tr("Temperature"), S::temperatureMin, S::temperatureMax, 0, tr("K"), "RawTemperature");
    tint_ = slider(tr("Tint"), S::tintMin, S::tintMax, 0, QString(), "RawTint");
    boost_ = slider(tr("Boost"), 0, 1, 2, QString(), "RawBoost");
    noise_ = slider(tr("Noise Reduction"), 0, 1, 2, QString(), "RawNoiseReduction");
    exposure_->setDefault(0);
    temperature_->setDefault(settings_.asShotTemperature);
    tint_->setDefault(settings_.asShotTint);
    boost_->setDefault(1);
    noise_->setDefault(0);
    noise_->setEnabled(settings_.supportsNoiseReduction);
    noise_->setToolTip(settings_.supportsNoiseReduction ? tr("Smooths grain, at the cost of fine detail") : tr("Not available for this camera"));
    connect(exposure_, &AdjustmentSlider::edited, this, [this](double v) { settings_.exposure = v, schedule(); });
    connect(temperature_, &AdjustmentSlider::edited, this, [this](double v) { settings_.temperature = v, schedule(); });
    connect(tint_, &AdjustmentSlider::edited, this, [this](double v) { settings_.tint = v, schedule(); });
    connect(boost_, &AdjustmentSlider::edited, this, [this](double v) { settings_.boost = v, schedule(); });
    connect(noise_, &AdjustmentSlider::edited, this, [this](double v) { settings_.noiseReduction = v, schedule(); });

    auto* toggles = new QHBoxLayout;
    toggles->setContentsMargins(token("size.rawDevelop.labelWidth"), 0, 0, 0);
    toggles->setSpacing(token("size.rawDevelop.toggleSpacing"));
    lens_ = new QCheckBox(tr("Lens Correction"), this);
    lens_->setObjectName(QStringLiteral("RawLensCorrection"));
    lens_->setEnabled(settings_.supportsLensCorrection);
    lens_->setToolTip(settings_.supportsLensCorrection ? tr("Removes the lens's distortion and vignetting") : tr("This file has no lens profile"));
    highlights_ = new QCheckBox(tr("Highlight Recovery"), this);
    highlights_->setObjectName(QStringLiteral("RawHighlightRecovery"));
    highlights_->setEnabled(settings_.supportsHighlightRecovery);
    highlights_->setToolTip(settings_.supportsHighlightRecovery ? tr("Brings back detail in bright areas the camera partly clipped")
                                                                : tr("Not available for this camera"));
    toggles->addWidget(lens_);
    toggles->addWidget(highlights_);
    toggles->addStretch(1);
    column->addLayout(toggles);
    connect(lens_, &QCheckBox::toggled, this, [this](bool on) {
        if (!syncing_) settings_.lensCorrection = on, schedule();
    });
    connect(highlights_, &QCheckBox::toggled, this, [this](bool on) {
        if (!syncing_) settings_.highlightRecovery = on, schedule();
    });

    auto* buttons = new QHBoxLayout;
    reset_ = new QPushButton(tr("Reset"), this);
    reset_->setObjectName(QStringLiteral("RawReset"));
    connect(reset_, &QPushButton::clicked, this, [this] {
        settings_.reset();
        schedule();
    });
    buttons->addWidget(reset_);
    buttons->addStretch(1);
    auto* cancel = new QPushButton(tr("Cancel"), this);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    buttons->addWidget(cancel);
    auto* cameraRaw = new QPushButton(tr("Camera Raw…"), this);
    cameraRaw->setObjectName(QStringLiteral("RawCameraRaw"));
    cameraRaw->setToolTip(tr("Import, then open the Camera Raw Filter"));
    connect(cameraRaw, &QPushButton::clicked, this, [this] {
        opensCameraRaw_ = true;
        accept();
    });
    buttons->addWidget(cameraRaw);
    auto* import = new QPushButton(tr("Import"), this);
    import->setObjectName(QStringLiteral("PrimaryButton"));
    import->setDefault(true);
    connect(import, &QPushButton::clicked, this, &QDialog::accept);
    buttons->addWidget(import);
    column->addLayout(buttons);

    // Just enough to gather a burst of slider steps into one develop.
    debounce_.setSingleShot(true);
    debounce_.setInterval(60);
    connect(&debounce_, &QTimer::timeout, this, &RawDevelopDialog::developNow);
    sync();
    developNow();
}

RawDevelopDialog::~RawDevelopDialog() { ++generation_; }

void RawDevelopDialog::setSettings(const RawDevelop::Settings& settings) {
    settings_ = settings;
    schedule();
}

bool RawDevelopDialog::isPreviewReady() const { return previewSettings_ == settings_.clamped() && !previewImage_.isNull(); }

void RawDevelopDialog::schedule() {
    sync();
    if (previewSettings_ == settings_.clamped()) return;
    working_->show();
    debounce_.start();
}

void RawDevelopDialog::developNow() {
    const int generation = ++generation_;
    const RawDevelop::Settings settings = settings_.clamped();
    const QString path = path_;
    const int limit = std::max(preview_->width(), preview_->height()) * int(std::ceil(devicePixelRatioF()));
    working_->show();
    QPointer<RawDevelopDialog> self(this);
    QThreadPool::globalInstance()->start([self, generation, settings, path, limit] {
        const QImage image = RawDevelop::develop(path, settings, limit);
        QMetaObject::invokeMethod(qApp, [self, generation, settings, image] {
            if (!self || generation != self->generation_) return;
            self->previewSettings_ = settings;
            if (!image.isNull()) self->previewImage_ = image;
            self->sync();
        }, Qt::QueuedConnection);
    });
}

void RawDevelopDialog::sync() {
    syncing_ = true;
    exposure_->setValue(settings_.exposure);
    temperature_->setValue(settings_.temperature);
    tint_->setValue(settings_.tint);
    boost_->setValue(settings_.boost);
    noise_->setValue(settings_.noiseReduction);
    lens_->setChecked(settings_.lensCorrection);
    highlights_->setChecked(settings_.highlightRecovery);
    reset_->setEnabled(!settings_.isAsShot());
    working_->setVisible(previewSettings_ != settings_.clamped());
    if (!previewImage_.isNull()) {
        const qreal ratio = devicePixelRatioF();
        QImage shown = previewImage_.scaled(preview_->size() * ratio, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                           .convertToFormat(QImage::Format_ARGB32_Premultiplied);
        shown.setDevicePixelRatio(ratio);
        preview_->setPixmap(QPixmap::fromImage(shown));
    }
    syncing_ = false;
}

} // namespace pe
