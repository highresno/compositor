#include "ui/Controls.h"

#include "theme/Theme.h"

#include <QComboBox>
#include <QEnterEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPushButton>
#include <QSlider>
#include <algorithm>
#include <cmath>

namespace pe {

// MARK: - ScrubLabel

void ScrubLabel::enterEvent(QEnterEvent* event) {
    setCursor(isEnabled() ? Qt::SizeHorCursor : Qt::ArrowCursor);
    QLabel::enterEvent(event);
}

void ScrubLabel::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return;
    scrubbing_ = true;
    lastX_ = event->position().x();
    emit scrubStarted();
}

void ScrubLabel::mouseMoveEvent(QMouseEvent* event) {
    if (!scrubbing_) return;
    const double delta = event->position().x() - lastX_;
    lastX_ = event->position().x();
    if (delta != 0) emit scrubbed((event->modifiers() & Qt::ShiftModifier) ? delta * 10 : delta);
}

void ScrubLabel::mouseReleaseEvent(QMouseEvent*) {
    if (!scrubbing_) return;
    scrubbing_ = false;
    emit scrubFinished();
}

// MARK: - StepField

void StepField::keyPressEvent(QKeyEvent* event) {
    if ((event->key() == Qt::Key_Up || event->key() == Qt::Key_Down) && step) {
        const int amount = (event->modifiers() & Qt::ShiftModifier) ? 10 : 1;
        step(event->key() == Qt::Key_Up ? amount : -amount);
        return;
    }
    if (event->key() == Qt::Key_Escape) {
        clearFocus();
        return;
    }
    QLineEdit::keyPressEvent(event);
}

// MARK: - NumberControl

void NumberControl::setTitle(const QString& title) {
    if (label_->text() == title) return;
    label_->setText(title);
    label_->setToolTip(tr("Drag sideways to change %1").arg(title));
}

NumberControl::NumberControl(const QString& title, int minimum, int maximum, bool slider, const QString& unit, QWidget* parent)
    : QWidget(parent), minimum_(minimum), maximum_(maximum) {
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(int(Theme::size(QStringLiteral("size.toolHeader.controlSpacing"))));
    auto* label = new ScrubLabel(title, this);
    label_ = label;
    label->setObjectName(QStringLiteral("ToolHeaderLabel"));
    label->setToolTip(tr("Drag sideways to change %1").arg(title));
    // Scrubbing moves a step a point; the fractional rest carries over so slow drags still move.
    connect(label, &ScrubLabel::scrubStarted, this, [this] {
        scrubRest_ = 0;
        emit dragStarted();
    });
    connect(label, &ScrubLabel::scrubFinished, this, &NumberControl::dragFinished);
    connect(label, &ScrubLabel::scrubbed, this, [this](double delta) {
        scrubRest_ += delta;
        const int whole = int(std::trunc(scrubRest_));
        if (whole == 0) return;
        scrubRest_ -= whole;
        apply(value_ + whole);
    });
    row->addWidget(label);
    if (slider) {
        slider_ = new QSlider(Qt::Horizontal, this);
        slider_->setObjectName(QStringLiteral("ToolHeaderSlider"));
        slider_->setRange(minimum, maximum);
        slider_->setFixedWidth(int(Theme::size(QStringLiteral("size.toolHeader.slider"))));
        slider_->setFocusPolicy(Qt::NoFocus);
        connect(slider_, &QSlider::valueChanged, this, [this](int value) {
            if (!slider_->signalsBlocked()) apply(value);
        });
        connect(slider_, &QSlider::sliderPressed, this, &NumberControl::dragStarted);
        connect(slider_, &QSlider::sliderReleased, this, &NumberControl::dragFinished);
        row->addWidget(slider_);
    }
    field_ = new StepField(this);
    field_->setObjectName(QStringLiteral("ToolHeaderField"));
    field_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    field_->setFixedWidth(int(Theme::size(QStringLiteral("size.toolHeader.field"))));
    field_->step = [this](int amount) { apply(value_ + amount); };
    connect(field_, &QLineEdit::editingFinished, this, [this] {
        bool ok = false;
        const double typed = field_->text().trimmed().remove(QLatin1Char('%')).toDouble(&ok);
        if (ok && std::isfinite(typed)) apply(int(std::lround(typed)));
        else setValue(value_);
    });
    auto* fieldBox = new QHBoxLayout;
    fieldBox->setSpacing(2);
    fieldBox->addWidget(field_);
    if (!unit.isEmpty()) {
        auto* suffix = new QLabel(unit, this);
        suffix->setObjectName(QStringLiteral("ToolHeaderUnit"));
        fieldBox->addWidget(suffix);
    }
    row->addLayout(fieldBox);
}

void NumberControl::setFieldToolTip(const QString& tip) { field_->setToolTip(tip); }

void NumberControl::setSliderMaximum(int maximum) {
    if (!slider_) return;
    const QSignalBlocker block(slider_);
    slider_->setMaximum(maximum);
    slider_->setValue(value_);
}

void NumberControl::setValue(int value) {
    value_ = std::clamp(value, minimum_, maximum_);
    if (!field_->hasFocus() || field_->text() != QString::number(value_)) field_->setText(QString::number(value_));
    if (slider_) {
        const QSignalBlocker block(slider_);
        slider_->setValue(value_);
    }
}

void NumberControl::apply(int value) {
    value = std::clamp(value, minimum_, maximum_);
    setValue(value);
    emit valueEdited(value);
}

// MARK: - ValueField

ValueField::ValueField(const QString& title, double minimum, double maximum, const QString& suffix, int fieldWidth, QWidget* parent)
    : QWidget(parent), minimum_(minimum), maximum_(maximum) {
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(int(Theme::size(QStringLiteral("size.toolHeader.valueSpacing"))));
    auto* label = new ScrubLabel(title, this);
    label->setObjectName(QStringLiteral("ToolHeaderUnit"));
    label->setToolTip(tr("Drag sideways to change %1").arg(title));
    connect(label, &ScrubLabel::scrubbed, this, [this](double delta) {
        value_ = std::clamp(value_ + delta, minimum_, maximum_);
        field_->setText(formatted(value_));
        emit changed(value_);
    });
    connect(label, &ScrubLabel::scrubFinished, this, &ValueField::finished);
    row->addWidget(label);
    field_ = new StepField(this);
    field_->setObjectName(QStringLiteral("ToolHeaderField"));
    field_->setAccessibleName(title);
    field_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    field_->setFixedWidth(fieldWidth);
    field_->step = [this](int amount) {
        value_ = std::clamp(value_ + amount, minimum_, maximum_);
        field_->setText(formatted(value_));
        emit changed(value_);
    };
    connect(field_, &QLineEdit::textEdited, this, [this](const QString& text) {
        bool ok = false;
        const double typed = text.trimmed().toDouble(&ok);
        if (!ok || !std::isfinite(typed) || typed < minimum_ || typed > maximum_) return;
        value_ = typed;
        emit changed(value_);
    });
    connect(field_, &QLineEdit::editingFinished, this, [this] {
        field_->setText(formatted(value_));
        emit finished();
    });
    // Return applies and lets go of the keyboard, so the tool keys work again.
    connect(field_, &QLineEdit::returnPressed, field_, [this] { field_->clearFocus(); });
    row->addWidget(field_);
    if (!suffix.isEmpty()) {
        auto* unit = new QLabel(suffix, this);
        unit->setObjectName(QStringLiteral("ToolHeaderUnit"));
        row->addWidget(unit);
    }
}

QString ValueField::formatted(double value) {
    return std::abs(value - std::round(value)) < 0.005 ? QString::number(qint64(std::round(value))) : QString::number(value, 'f', 2);
}

void ValueField::setValue(double value) {
    value_ = value;
    if (!field_->hasFocus()) field_->setText(formatted(value));
}

// MARK: - SegmentedControl

SegmentedControl::SegmentedControl(const QStringList& titles, QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("SegmentedControl"));
    setAttribute(Qt::WA_StyledBackground);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(2, 2, 2, 2);
    row->setSpacing(0);
    for (int index = 0; index < titles.size(); ++index) {
        auto* button = new QPushButton(titles[index], this);
        button->setObjectName(QStringLiteral("SegmentButton"));
        button->setCheckable(true);
        button->setFocusPolicy(Qt::NoFocus);
        connect(button, &QPushButton::clicked, this, [this, index] {
            setCurrent(index);
            emit picked(index);
        });
        buttons_.append(button);
        row->addWidget(button);
    }
    setCurrent(0);
}

void SegmentedControl::setCurrent(int index) {
    current_ = index;
    for (int i = 0; i < buttons_.size(); ++i) buttons_[i]->setChecked(i == index);
}

void SegmentedControl::setSegmentToolTip(int index, const QString& tip) {
    if (index >= 0 && index < buttons_.size()) buttons_[index]->setToolTip(tip);
}

ChoiceControl::ChoiceControl(const QString& title, const QStringList& items, QWidget* parent) : QWidget(parent) {
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(int(Theme::size(QStringLiteral("size.toolHeader.controlSpacing"))));
    auto* label = new QLabel(title, this);
    label->setObjectName(QStringLiteral("ToolHeaderLabel"));
    row->addWidget(label);
    combo_ = new QComboBox(this);
    combo_->addItems(items);
    combo_->setFocusPolicy(Qt::NoFocus);
    label->setBuddy(combo_);
    row->addWidget(combo_, 0, Qt::AlignVCenter);
    connect(combo_, &QComboBox::activated, this, &ChoiceControl::picked);
}

void ChoiceControl::setCurrent(int index) {
    const QSignalBlocker block(combo_);
    combo_->setCurrentIndex(index);
}

int ChoiceControl::current() const { return combo_->currentIndex(); }

} // namespace pe
