#pragma once

#include <functional>

#include "document/Document.h"
#include "document/ImageExport.h"

#include <QDialog>
#include <QImage>
#include <QTimer>
#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QToolButton;
class QGridLayout;

namespace pe {

class SegmentedControl;

// The Export As preview: the image as written, fitted or zoomed (1 is 100%, one image pixel a screen pixel), dragged
// or scrolled around; double-click switches between Fit and 100% (JPEGPreview).
class ExportPreview : public QWidget {
    Q_OBJECT
public:
    explicit ExportPreview(QWidget* parent = nullptr);
    void setImage(const QImage& image, QSize pixelSize);
    void setBusy(bool busy);
    std::optional<double> zoom() const { return zoom_; } // Nil fits the whole image.
    void setZoom(std::optional<double> zoom);
    double shownZoom() const;
    void zoomBy(int direction);
    static std::optional<double> step(double zoom, int direction);
    QRectF imageRect() const; // Where the image is drawn.

signals:
    void zoomChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;

private:
    void clampOffset();
    QImage image_;
    QSize pixelSize_;
    std::optional<double> zoom_;
    QPointF center_{0.5, 0.5}; // The image point in the middle of the view, as a share of its size.
    std::optional<QPointF> dragStart_;
    QPointF dragCenter_;
    bool busy_ = false;
};

// File › Export As… (ExportAsSheet.swift): the flattened canvas as JPEG, PNG, TIFF, PDF or a Channel Pack texture, sized
// and previewed as it will be written, with its file size. Export… hands back the bytes to save.
class ExportDialog : public QDialog {
    Q_OBJECT
public:
    ExportDialog(const Document& document, ExportFormat format, QWidget* parent = nullptr);
    ~ExportDialog() override;

    const ExportSettings& settings() const { return settings_; }
    // Once the preview of the current settings is ready.
    bool isReady() const;
    const ExportResult& result() const { return result_; }
    void setFormat(ExportFormat format);
    void setScale(double scale);
    void setWidth(int width);
    void setHeight(int height);
    void setQuality(double quality);
    void setSixteenBit(bool on);
    void setGifLoopsForever(bool loops);
    void setGifKeepsTransparency(bool keeps);
    void setChannel(int channel, const ChannelSource& source);
    // RGB or CMYK for JPEG, TIFF and PDF; CMYK goes through `profile` (View › CMYK › Profile's).
    void setCmyk(bool on);
    bool cmyk() const { return cmyk_; }
    void setCmykProfile(const std::optional<CmykProfile>& profile);
    // Load Profile…: asks for a profile and gives back the one now chosen.
    std::function<std::optional<CmykProfile>()> loadProfile;
    ExportPreview* preview() const { return preview_; }
    // The JPEG quality the last export used, which the next starts from; Channel Pack's choices for each document.
    static constexpr const char* qualityKey = "export/jpegQuality";

private:
    void sync();
    void schedule();
    void encodeNow();
    void finished(int generation, ExportSettings settings, ExportResult result);

    Document document_;
    QImage flattened_;
    ExportSettings settings_;
    ExportResult result_;
    std::optional<ExportSettings> resultSettings_;
    int generation_ = 0;
    QTimer debounce_;
    bool syncing_ = false;

    ExportPreview* preview_ = nullptr;
    QPushButton* fit_ = nullptr;
    QPushButton* zoomIn_ = nullptr;
    QPushButton* zoomOut_ = nullptr;
    SegmentedControl* everyday_ = nullptr;
    QPushButton* more_ = nullptr;
    QWidget* sizeRow_ = nullptr;
    QLineEdit* widthField_ = nullptr;
    QLineEdit* heightField_ = nullptr;
    QPushButton* scaleButton_ = nullptr;
    QWidget* qualityRow_ = nullptr;
    QSlider* quality_ = nullptr;
    QLabel* qualityLabel_ = nullptr;
    QWidget* pageRow_ = nullptr;
    QWidget* changesRow_ = nullptr;
    QLabel* changes_ = nullptr;
    QLabel* page_ = nullptr;
    bool cmyk_ = false; // Off each time, as most exports are for screens.
    std::optional<CmykProfile> profile_;
    QWidget* colorRow_ = nullptr;
    QPushButton* color_ = nullptr;
    QPushButton* loadProfile_ = nullptr;
    QWidget* backgroundRow_ = nullptr;
    QToolButton* background_ = nullptr;
    QWidget* depthRow_ = nullptr;
    QCheckBox* sixteenBit_ = nullptr;
    QWidget* loopRow_ = nullptr;
    SegmentedControl* loop_ = nullptr;
    QWidget* transparencyRow_ = nullptr;
    QCheckBox* transparency_ = nullptr;
    QWidget* framesRow_ = nullptr;
    QList<QWidget*> channelRows_;
    QList<QComboBox*> channels_;
    QLabel* summary_ = nullptr;
    QLabel* fileSize_ = nullptr;
    QLabel* error_ = nullptr;
    QPushButton* export_ = nullptr;
};

} // namespace pe
