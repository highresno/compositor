#include "ui/StatusBar.h"

#include "theme/Theme.h"

#include <QHBoxLayout>
#include <QLabel>

namespace pe {

StatusBar::StatusBar(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("StatusBar"));
    setAttribute(Qt::WA_StyledBackground);
    auto* layout = new QHBoxLayout(this);
    const int padding = Theme::size(QStringLiteral("size.statusBar.paddingX"));
    layout->setContentsMargins(padding, 0, padding, 0);
    layout->setSpacing(Theme::size(QStringLiteral("size.statusBar.spacing")));
    zoom_ = new QLabel(this);
    size_ = new QLabel(this);
    mode_ = new QLabel(this);
    measure_ = new QLabel(this);
    measure_->setObjectName(QStringLiteral("StatusMeasure"));
    measure_->hide();
    hint_ = new QLabel(this);
    hint_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    hint_->setMinimumWidth(0);
    hint_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(zoom_);
    layout->addWidget(size_);
    layout->addWidget(measure_);
    layout->addWidget(mode_);
    layout->addWidget(hint_, 1);
    setDocumentInfo({}, {});
}

void StatusBar::setDocumentInfo(const QString& zoom, const QString& size) {
    const bool open = !size.isEmpty();
    zoom_->setText(open ? zoom : tr("Ready when you are"));
    size_->setVisible(open);
    mode_->setVisible(open);
    size_->setText(size);
    mode_->setText(tr("sRGB · Transparent"));
}

void StatusBar::setMeasure(const QString& text) {
    measure_->setText(text);
    measure_->setVisible(!text.isEmpty());
}

QString StatusBar::measure() const { return measure_->text(); }

void StatusBar::setHint(const QString& hint) {
    hint_->setText(hint);
}

} // namespace pe
