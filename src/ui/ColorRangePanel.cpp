#include "ui/ColorRangePanel.h"

#include "document/EditorSession.h"
#include "theme/Theme.h"
#include "ui/AdjustmentControls.h"

#include <QApplication>
#include <QCheckBox>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }

constexpr EditorSession::HueSample modes[] = {EditorSession::HueSample::Replace, EditorSession::HueSample::Add,
                                              EditorSession::HueSample::Remove};

// What a click does now: Alt takes away, Shift adds, otherwise the eyedropper chosen.
EditorSession::HueSample effectiveMode(EditorSession::HueSample chosen) {
    const Qt::KeyboardModifiers held = QGuiApplication::queryKeyboardModifiers();
    if (held & Qt::AltModifier) return EditorSession::HueSample::Remove;
    if (held & Qt::ShiftModifier) return EditorSession::HueSample::Add;
    return chosen;
}

} // namespace

ColorRangePanel::ColorRangePanel(EditorSession* session, QWidget* parent) : QDialog(parent), session_(session) {
    setObjectName(QStringLiteral("ColorRangePanel"));
    setAttribute(Qt::WA_DeleteOnClose);
    setModal(false);
    setWindowFlag(Qt::Tool);
    setWindowTitle(tr("Color Range"));
    auto* layout = new QVBoxLayout(this);
    const int padding = token("size.adjust.padding");
    layout->setContentsMargins(padding, padding, padding, padding);
    layout->setSpacing(token("size.adjust.spacing"));

    auto* samplerRow = new QHBoxLayout;
    samplerRow->setSpacing(6);
    const QString names[] = {tr("Replace color"), tr("Add color"), tr("Remove color")};
    const QString tips[] = {tr("Click the image to select that color"), tr("Click the image to add that color to the selection"),
                            tr("Click the image to take that color out of the selection")};
    for (int i = 0; i < 3; ++i) {
        auto* button = new QToolButton(this);
        button->setObjectName(QStringLiteral("AdjustmentSampler"));
        button->setAccessibleName(names[i]);
        button->setToolTip(tips[i]);
        button->setIcon(eyedropperIcon(i));
        button->setCheckable(true);
        button->setAutoRaise(true);
        button->setFixedSize(token("size.adjust.sampleButton"), token("size.adjust.sampleButton") - 4);
        samplerRow->addWidget(button);
        samplers_.append(button);
        const auto mode = modes[i];
        connect(button, &QToolButton::clicked, this, [this, mode] {
            session_->setColorRangeSampleMode(mode);
            sync();
        });
    }
    samplerRow->addStretch(1);
    layout->addLayout(samplerRow);

    preview_ = new QLabel(this);
    preview_->setObjectName(QStringLiteral("ColorRangePreview"));
    preview_->setAlignment(Qt::AlignCenter);
    layout->addWidget(preview_, 0, Qt::AlignHCenter);

    hint_ = new QLabel(this);
    hint_->setObjectName(QStringLiteral("AdjustmentCaption"));
    hint_->setWordWrap(true);
    layout->addWidget(hint_);

    fuzziness_ = new AdjustmentSlider(tr("Fuzziness"), EditorSession::ColorRangeEdit::minFuzziness,
                                      EditorSession::ColorRangeEdit::maxFuzziness, 0, {}, false, this);
    fuzziness_->setObjectName(QStringLiteral("ColorRangeFuzziness"));
    fuzziness_->setToolTip(tr("How far a color may be from the picked ones and still be selected"));
    fuzziness_->setDefault(40);
    fuzziness_->setLabelWidth(fuzziness_->labelHint());
    layout->addWidget(fuzziness_);
    connect(fuzziness_, &AdjustmentSlider::edited, this, [this](double value) {
        if (!syncing_) session_->setColorRangeFuzziness(value);
    });

    invert_ = new QCheckBox(tr("Invert"), this);
    invert_->setObjectName(QStringLiteral("ColorRangeInvert"));
    invert_->setToolTip(tr("Select everything except those colors, such as all but a green screen"));
    layout->addWidget(invert_);
    connect(invert_, &QCheckBox::toggled, this, [this](bool on) {
        if (!syncing_) session_->setColorRangeInvert(on);
    });

    error_ = new QLabel(this);
    error_->setObjectName(QStringLiteral("ColorRangeError"));
    error_->setWordWrap(true);
    error_->setStyleSheet(QStringLiteral("color: %1;").arg(Theme::color(QStringLiteral("color.warning")).name()));
    error_->hide();
    layout->addWidget(error_);

    auto* line = new QFrame(this);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(1);
    layout->addWidget(line);
    auto* buttons = new QHBoxLayout;
    auto* cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("ColorRangeCancel"));
    auto* ok = new QPushButton(tr("OK"), this);
    ok->setObjectName(QStringLiteral("PrimaryButton"));
    ok->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addStretch(1);
    buttons->addWidget(ok);
    layout->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &ColorRangePanel::reject);
    connect(ok, &QPushButton::clicked, this, &ColorRangePanel::accept);

    setFixedWidth(token("size.adjust.colorRangeWidth"));
    connect(session_, &EditorSession::colorRangeChanged, this, [this] {
        if (!session_->colorRange()) {
            // Ended elsewhere (another project, undo): nothing left to keep or cancel.
            QDialog::reject();
            return;
        }
        sync();
    });
    // Holding Shift or Alt lights up the eyedropper a click will use.
    qApp->installEventFilter(this);
    sync();
}

bool ColorRangePanel::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Shift || key == Qt::Key_Alt) sync();
    }
    return QDialog::eventFilter(watched, event);
}

void ColorRangePanel::sync() {
    const auto& edit = session_->colorRange();
    if (!edit) return;
    syncing_ = true;
    const auto mode = effectiveMode(edit->sampleMode);
    for (int i = 0; i < samplers_.size(); ++i) samplers_[i]->setChecked(modes[i] == mode);
    // The selection in black and white, white where selected, shaped like the canvas: black until a color is picked.
    const QSize box(token("size.adjust.colorRangePreviewWidth"), token("size.adjust.colorRangePreviewHeight"));
    const QSize size = edit->image.isNull() ? box : edit->image.size().scaled(box, Qt::KeepAspectRatio).expandedTo(QSize(1, 1));
    const qreal ratio = devicePixelRatioF();
    QPixmap picture(size * ratio);
    picture.setDevicePixelRatio(ratio);
    picture.fill(Qt::black);
    if (!edit->preview.isNull()) {
        QPainter painter(&picture);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(QRect(QPoint(0, 0), size), edit->preview);
    }
    {
        QPainter painter(&picture);
        painter.setPen(Theme::color(QStringLiteral("color.preview.edge")));
        painter.drawRect(QRectF(0.5, 0.5, size.width() - 1, size.height() - 1));
    }
    preview_->setPixmap(picture);
    preview_->setFixedSize(size);
    hint_->setText(edit->hasColors() ? tr("Shift-click adds a color, Alt-click takes one away.")
                                     : tr("Click the image to pick the color to select."));
    fuzziness_->setValue(edit->fuzziness);
    invert_->setChecked(edit->invert);
    error_->setText(edit->error);
    error_->setVisible(!edit->error.isEmpty());
    syncing_ = false;
}

void ColorRangePanel::accept() {
    qApp->removeEventFilter(this);
    session_->commitColorRange();
    QDialog::accept();
}

void ColorRangePanel::reject() {
    qApp->removeEventFilter(this);
    session_->cancelColorRange();
    QDialog::reject();
}

} // namespace pe
