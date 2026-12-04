#pragma once

#include "document/RawDevelop.h"

#include <QDialog>
#include <QTimer>

class QCheckBox;
class QLabel;
class QPushButton;

namespace pe {

class AdjustmentSlider;

// Develop "<file>" (RawDevelopSheet.swift): a camera RAW's exposure, white balance, Boost, noise reduction, lens
// correction and highlight recovery, chosen on a preview developed at screen size while the sliders move, before the
// full frame comes in. Import, or Camera Raw… to go on into the Camera Raw filter.
class RawDevelopDialog : public QDialog {
    Q_OBJECT
public:
    RawDevelopDialog(const QString& path, const RawDevelop::Settings& settings, QWidget* parent = nullptr);
    ~RawDevelopDialog() override;

    const RawDevelop::Settings& settings() const { return settings_; }
    void setSettings(const RawDevelop::Settings& settings);
    // Camera Raw… rather than Import.
    bool opensCameraRaw() const { return opensCameraRaw_; }
    // Once the preview of the current settings is in.
    bool isPreviewReady() const;
    QImage previewImage() const { return previewImage_; }

private:
    void sync();
    void schedule();
    void developNow();

    QString path_;
    RawDevelop::Settings settings_;
    std::optional<RawDevelop::Settings> previewSettings_;
    QImage previewImage_;
    int generation_ = 0;
    QTimer debounce_;
    bool syncing_ = false;
    bool opensCameraRaw_ = false;

    QLabel* preview_ = nullptr;
    QLabel* working_ = nullptr;
    AdjustmentSlider* exposure_ = nullptr;
    AdjustmentSlider* temperature_ = nullptr;
    AdjustmentSlider* tint_ = nullptr;
    AdjustmentSlider* boost_ = nullptr;
    AdjustmentSlider* noise_ = nullptr;
    QCheckBox* lens_ = nullptr;
    QCheckBox* highlights_ = nullptr;
    QPushButton* reset_ = nullptr;
};

} // namespace pe
