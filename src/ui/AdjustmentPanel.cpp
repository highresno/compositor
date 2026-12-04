#include "ui/AdjustmentPanel.h"

#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/AdjustmentControls.h"
#include "ui/CameraRawPanel.h"
#include "ui/Controls.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleValidator>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }

QLabel* caption(QWidget* parent, const QString& text = {}) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("AdjustmentCaption"));
    label->setWordWrap(true);
    return label;
}

QFrame* divider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(1);
    return line;
}

QComboBox* channelPicker(QWidget* parent) {
    auto* combo = new QComboBox(parent);
    combo->setObjectName(QStringLiteral("AdjustmentChannel"));
    combo->setAccessibleName(QObject::tr("Channel"));
    for (LevelsChannel channel : {LevelsChannel::RGB, LevelsChannel::Red, LevelsChannel::Green, LevelsChannel::Blue})
        combo->addItem(levelsChannelName(channel));
    combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    return combo;
}

// The eyedropper, with a plus or minus badge for Add and Remove (HueSampleMode).
QIcon eyedropperIcon(int badge) {
    const QIcon base = Icons::get(Icon::ToolEyedropper);
    if (badge == 0) return base;
    QIcon result;
    for (const QIcon::Mode mode : {QIcon::Normal, QIcon::Disabled}) {
        const int size = 16;
        QPixmap pixmap(size * 2, size * 2);
        pixmap.setDevicePixelRatio(2);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        base.paint(&painter, QRect(0, 0, size, size), Qt::AlignCenter, mode);
        const QColor ink = Theme::color(mode == QIcon::Disabled ? QStringLiteral("color.ink.disabled") : QStringLiteral("color.ink"));
        const QRectF dot(size - 8, size - 8, 8, 8);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawEllipse(dot);
        painter.setPen(QPen(Theme::color(QStringLiteral("color.surface.editor")), 1.4));
        painter.drawLine(QPointF(dot.left() + 2, dot.center().y()), QPointF(dot.right() - 2, dot.center().y()));
        if (badge > 0) painter.drawLine(QPointF(dot.center().x(), dot.top() + 2), QPointF(dot.center().x(), dot.bottom() - 2));
        painter.end();
        result.addPixmap(pixmap, mode);
    }
    return result;
}

QToolButton* toolToggle(QWidget* parent, const QIcon& icon, const QString& name, const QString& tip) {
    auto* button = new QToolButton(parent);
    button->setObjectName(QStringLiteral("AdjustmentSampler"));
    button->setAccessibleName(name);
    button->setToolTip(tip);
    button->setIcon(icon);
    button->setCheckable(true);
    button->setAutoRaise(true);
    button->setFixedSize(token("size.adjust.sampleButton"), token("size.adjust.sampleButton") - 4);
    return button;
}

void setSwatch(QToolButton* swatch, const QColor& color) {
    swatch->setStyleSheet(QStringLiteral("QToolButton#AdjustmentSwatch { background: %1; border: 1px solid rgba(128, 128, 128, 0.5); border-radius: 4px; }").arg(color.name()));
}

} // namespace

AdjustmentPanel::AdjustmentPanel(EditorSession* session, QWidget* parent)
    : QDialog(parent), session_(session), kind_(session->adjustmentEdit() ? session->adjustmentEdit()->settings.kind : AdjustmentKind::Levels) {
    setObjectName(QStringLiteral("AdjustmentPanel"));
    setAttribute(Qt::WA_DeleteOnClose);
    setModal(false);
    setWindowFlag(Qt::Tool);
    setWindowTitle(adjustmentName(kind_));
    auto* layout = new QVBoxLayout(this);
    const int padding = token("size.adjust.padding");
    layout->setContentsMargins(padding, padding, padding, padding);
    layout->setSpacing(token("size.adjust.spacing"));
    body_ = layout;
    switch (kind_) {
    case AdjustmentKind::Levels: buildLevels(); break;
    case AdjustmentKind::Curves: buildCurves(); break;
    case AdjustmentKind::HueSaturation: buildHueSaturation(); break;
    case AdjustmentKind::CameraRaw: body_->addWidget(new CameraRawPanel(session_, this), 1); break;
    default: buildFilter(); break;
    }
    if (const auto filter = filterKind(kind_)) {
        // Why it can't make anything here, while that's so.
        QLabel* failure = caption(this, Filters::failureMessage(*filter));
        failure->setObjectName(QStringLiteral("FilterFailure"));
        failure->hide();
        body_->addWidget(failure);
        QLabel* finding = caption(this, tr("Finding the subject…"));
        finding->setObjectName(QStringLiteral("FindingSubject"));
        finding->hide();
        body_->addWidget(finding);
        syncs_.append([this, failure, finding](const AdjustmentSettings&) {
            const auto* edit = session_->adjustmentEdit();
            finding->setVisible(edit && edit->finding);
            failure->setVisible(edit && edit->failed && !edit->finding);
        });
    }
    addFooter();
    alignLabels();
    const int width = kind_ == AdjustmentKind::Levels ? token("size.adjust.levelsWidth")
        : kind_ == AdjustmentKind::HueSaturation   ? token("size.adjust.hueWidth")
        : kind_ == AdjustmentKind::CameraRaw       ? token("size.adjust.cameraRawWidth")
                                                   : token("size.adjust.filterWidth");
    setFixedWidth(width);
    // Camera Raw's sections scroll inside a tall column.
    if (kind_ == AdjustmentKind::CameraRaw) setFixedHeight(token("size.adjust.cameraRawHeight"));
    connect(session_, &EditorSession::adjustmentChanged, this, [this] {
        if (!session_->adjustmentEdit()) {
            // Ended elsewhere (undo, another project): nothing left to apply or cancel.
            QDialog::reject();
            return;
        }
        sync();
    });
    sync();
}

AdjustmentSettings AdjustmentPanel::settings() const {
    return session_->adjustmentEdit() ? session_->adjustmentEdit()->settings : AdjustmentSettings{};
}

void AdjustmentPanel::update(const std::function<void(AdjustmentSettings&)>& change) {
    if (syncing_ || !session_->adjustmentEdit()) return;
    AdjustmentSettings value = settings();
    change(value);
    session_->updateAdjustment(value, session_->adjustmentEdit()->preview);
}

void AdjustmentPanel::sync() {
    const auto* edit = session_->adjustmentEdit();
    if (!edit) return;
    syncing_ = true;
    for (const auto& show : syncs_) show(edit->settings);
    if (preview_) preview_->setChecked(edit->preview);
    syncing_ = false;
}

void AdjustmentPanel::accept() {
    session_->commitAdjustment();
    QDialog::accept();
}

void AdjustmentPanel::reject() {
    session_->cancelAdjustment();
    QDialog::reject();
}

void AdjustmentPanel::alignLabels() {
    int widest = token("size.adjust.labelWidth");
    for (AdjustmentSlider* slider : sliders_) widest = std::max(widest, slider->labelHint());
    if (kind_ == AdjustmentKind::HueSaturation) widest = token("size.adjust.hueLabel");
    for (AdjustmentSlider* slider : sliders_) slider->setLabelWidth(widest);
}

AdjustmentSlider* AdjustmentPanel::addSlider(QVBoxLayout* layout, const QString& title, double minimum, double maximum, int decimals,
                                             const QString& unit, bool logarithmic,
                                             std::function<double&(AdjustmentSettings&)> field) {
    auto* slider = new AdjustmentSlider(title, minimum, maximum, decimals, unit, logarithmic, this);
    // A double-click puts back the filter's default.
    AdjustmentSettings defaults;
    slider->setDefault(field(defaults));
    connect(slider, &AdjustmentSlider::edited, this, [this, field](double value) { update([&](AdjustmentSettings& s) { field(s) = value; }); });
    syncs_.append([slider, field](const AdjustmentSettings& s) {
        AdjustmentSettings copy = s;
        slider->setValue(field(copy));
    });
    sliders_.append(slider);
    layout->addWidget(slider);
    return slider;
}

// MARK: - Levels (LevelsSheet.swift)

void AdjustmentPanel::buildLevels() {
    auto* top = new QHBoxLayout;
    auto* channel = channelPicker(this);
    top->addWidget(channel);
    top->addStretch(1);
    auto* reset = new QPushButton(tr("Reset"), this);
    reset->setObjectName(QStringLiteral("AdjustmentReset"));
    top->addWidget(reset);
    body_->addLayout(top);
    connect(channel, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int index) { update([index](AdjustmentSettings& s) { s.levels.channel = LevelsChannel(index); }); });
    connect(reset, &QPushButton::clicked, this, [this] {
        session_->setAdjustmentSampler(std::nullopt, std::nullopt, false);
        update([](AdjustmentSettings& s) { s.levels = LevelsSettings(); });
    });

    auto* graphs = new QVBoxLayout;
    graphs->setSpacing(0);
    auto* input = new LevelsInputGraph(this);
    graphs->addWidget(input);
    body_->addLayout(graphs);
    connect(input, &LevelsInputGraph::rangeEdited, this, [this](const LevelRange& range) {
        update([&](AdjustmentSettings& s) { s.levels.setCurrent(range); });
    });

    // Typed values, each under a small title that scrubs it.
    struct Field {
        const char* name;
        double LevelRange::*member;
        int decimals;
    };
    const auto fieldRow = [this](std::initializer_list<Field> fields) {
        auto* row = new QHBoxLayout;
        bool first = true;
        for (const Field& field : fields) {
            if (!first) row->addStretch(1);
            first = false;
            auto* column = new QVBoxLayout;
            column->setSpacing(5);
            const QString name = tr(field.name);
            column->addWidget(caption(this, name));
            auto* edit = new QLineEdit(this);
            edit->setObjectName(QStringLiteral("levels") + QString(name).remove(QLatin1Char(' ')));
            edit->setAccessibleName(name);
            edit->setAlignment(Qt::AlignRight);
            edit->setFixedWidth(token("size.adjust.levelsField"));
            auto* validator = new QDoubleValidator(edit);
            validator->setLocale(QLocale::c());
            edit->setValidator(validator);
            column->addWidget(edit);
            row->addLayout(column);
            const auto member = field.member;
            const int decimals = field.decimals;
            const bool gamma = QLatin1String(field.name) == QLatin1String("Gamma");
            connect(edit, &QLineEdit::editingFinished, this, [this, edit, member, gamma] {
                bool ok = false;
                const double typed = QLocale::c().toDouble(edit->text(), &ok);
                if (!ok) {
                    sync();
                    return;
                }
                update([&](AdjustmentSettings& s) {
                    LevelRange range = s.levels.current();
                    range.*member = gamma ? std::min(9.99, std::max(0.1, typed)) : std::min(255.0, std::max(0.0, typed));
                    s.levels.setCurrent(range);
                });
            });
            syncs_.append([edit, member, decimals](const AdjustmentSettings& s) {
                if (!edit->hasFocus()) edit->setText(QLocale::c().toString(s.levels.current().*member, 'f', decimals));
            });
        }
        body_->addLayout(row);
    };
    fieldRow({{QT_TR_NOOP("Input black"), &LevelRange::black, 0}, {QT_TR_NOOP("Gamma"), &LevelRange::gamma, 2},
              {QT_TR_NOOP("Input white"), &LevelRange::white, 0}});
    auto* output = new LevelsOutputBar(this);
    body_->addWidget(output);
    connect(output, &LevelsOutputBar::rangeEdited, this, [this](const LevelRange& range) {
        update([&](AdjustmentSettings& s) { s.levels.setCurrent(range); });
    });
    fieldRow({{QT_TR_NOOP("Output black"), &LevelRange::outputBlack, 0}, {QT_TR_NOOP("Output white"), &LevelRange::outputWhite, 0}});

    auto* sampleRow = new QHBoxLayout;
    sampleRow->addWidget(caption(this, tr("Sample")));
    QList<QPushButton*> samplers;
    for (LevelsSample mode : {LevelsSample::Black, LevelsSample::Gray, LevelsSample::White}) {
        auto* button = new QPushButton(Icons::get(Icon::ToolEyedropper), levelsSampleName(mode), this);
        button->setObjectName(QStringLiteral("LevelsSample"));
        button->setCheckable(true);
        sampleRow->addWidget(button);
        samplers.append(button);
        connect(button, &QPushButton::clicked, this, [this, mode] {
            const auto* edit = session_->adjustmentEdit();
            if (!edit) return;
            session_->setAdjustmentSampler(edit->levelsSample == mode ? std::nullopt : std::optional(mode), std::nullopt, false);
        });
    }
    sampleRow->addStretch(1);
    body_->addLayout(sampleRow);
    auto* sampleHint = caption(this);
    body_->addWidget(sampleHint);

    auto* autoColumn = new QVBoxLayout;
    autoColumn->setSpacing(6);
    autoColumn->addWidget(caption(this, tr("Auto")));
    auto* autoRow = new QHBoxLayout;
    for (LevelsAuto mode : {LevelsAuto::Contrast, LevelsAuto::Color, LevelsAuto::Neutral}) {
        auto* button = new QPushButton(levelsAutoName(mode), this);
        button->setObjectName(QStringLiteral("LevelsAuto"));
        autoRow->addWidget(button);
        connect(button, &QPushButton::clicked, this, [this, mode] {
            session_->setAdjustmentSampler(std::nullopt, std::nullopt, false);
            session_->autoLevelsAdjustment(mode);
        });
    }
    autoRow->addStretch(1);
    autoColumn->addLayout(autoRow);
    body_->addLayout(autoColumn);

    syncs_.append([this, channel, input, output, samplers, sampleHint](const AdjustmentSettings& s) {
        channel->setCurrentIndex(int(s.levels.channel));
        const auto* edit = session_->adjustmentEdit();
        input->set(edit->histogram[size_t(s.levels.channel)], s.levels.channel, s.levels.current());
        output->set(s.levels.current());
        const LevelsSample modes[] = {LevelsSample::Black, LevelsSample::Gray, LevelsSample::White};
        for (int i = 0; i < samplers.size(); ++i) samplers[i]->setChecked(edit->levelsSample == modes[i]);
        sampleHint->setVisible(edit->levelsSample.has_value());
        if (edit->levelsSample)
            sampleHint->setText(tr("Click the original layer to set %1. Click the eyedropper again to stop.")
                                    .arg(levelsSampleName(*edit->levelsSample).toLower()));
    });
}

// MARK: - Curves (CurvesControls.swift)

void AdjustmentPanel::buildCurves() {
    auto* channel = channelPicker(this);
    auto* top = new QHBoxLayout;
    top->addWidget(channel);
    top->addStretch(1);
    body_->addLayout(top);
    auto* graph = new CurvesGraph(this);
    body_->addWidget(graph);
    body_->addWidget(caption(this, tr("Click to add a point. Drag to adjust.")));
    auto* pointRow = new QHBoxLayout;
    auto* point = new QLabel(this);
    point->setObjectName(QStringLiteral("CurvesPoint"));
    pointRow->addWidget(point);
    pointRow->addStretch(1);
    auto* remove = new QPushButton(tr("Remove point"), this);
    remove->setObjectName(QStringLiteral("CurvesRemove"));
    pointRow->addWidget(remove);
    body_->addLayout(pointRow);
    auto* reset = new QPushButton(this);
    reset->setObjectName(QStringLiteral("CurvesReset"));
    auto* resetRow = new QHBoxLayout;
    resetRow->addWidget(reset);
    resetRow->addStretch(1);
    body_->addLayout(resetRow);

    const auto showPoint = [graph, point, remove] {
        const auto& points = graph->settings().channels[size_t(graph->settings().channel)];
        const auto selected = graph->selected();
        const bool valid = selected && *selected >= 0 && *selected < points.size();
        point->setText(valid ? tr("Input %1 · Output %2").arg(int(points[*selected].x)).arg(int(points[*selected].y)) : QString());
        remove->setEnabled(valid && *selected > 0 && *selected < points.size() - 1);
    };
    connect(channel, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int index) { update([index](AdjustmentSettings& s) { s.curves.channel = LevelsChannel(index); }); });
    connect(graph, &CurvesGraph::edited, this, [this](const CurvesSettings& curves) { update([&](AdjustmentSettings& s) { s.curves = curves; }); });
    connect(graph, &CurvesGraph::selectionChanged, this, showPoint);
    connect(remove, &QPushButton::clicked, this, [this, graph] {
        const auto selected = graph->selected();
        CurvesSettings curves = graph->settings();
        auto& points = curves.channels[size_t(curves.channel)];
        if (!selected || *selected <= 0 || *selected >= points.size() - 1) return;
        points.removeAt(*selected);
        graph->setSelected(std::nullopt);
        update([&](AdjustmentSettings& s) { s.curves = curves; });
    });
    // On RGB, where the color channels show too, it resets them all; on a color channel, just that one.
    connect(reset, &QPushButton::clicked, this, [this, graph] {
        CurvesSettings curves = graph->settings();
        const QList<CurvePoint> straight{{0, 0}, {255, 255}};
        if (curves.channel == LevelsChannel::RGB) {
            for (auto& points : curves.channels) points = straight;
        } else {
            curves.channels[size_t(curves.channel)] = straight;
        }
        graph->setSelected(std::nullopt);
        update([&](AdjustmentSettings& s) { s.curves = curves; });
    });
    syncs_.append([channel, graph, reset, showPoint](const AdjustmentSettings& s) {
        channel->setCurrentIndex(int(s.curves.channel));
        graph->setSettings(s.curves);
        reset->setText(s.curves.channel == LevelsChannel::RGB ? tr("Reset all") : tr("Reset curve"));
        showPoint();
    });
}

// MARK: - Hue/Saturation (HueSaturationSheet.swift)

void AdjustmentPanel::buildHueSaturation() {
    auto* top = new QHBoxLayout;
    top->setSpacing(12);
    auto* range = new QComboBox(this);
    range->setObjectName(QStringLiteral("HueRange"));
    range->setAccessibleName(tr("Range"));
    for (int i = 0; i <= int(ColorRange::Magentas); ++i) range->addItem(colorRangeName(ColorRange(i)));
    range->setFixedWidth(token("size.adjust.rangePicker"));
    top->addWidget(range);
    top->addStretch(1);
    auto* samplers = new QWidget(this);
    auto* samplerRow = new QHBoxLayout(samplers);
    samplerRow->setContentsMargins(0, 0, 0, 0);
    samplerRow->setSpacing(6);
    const EditorSession::HueSample modes[] = {EditorSession::HueSample::Replace, EditorSession::HueSample::Add, EditorSession::HueSample::Remove};
    const QString names[] = {tr("Sample color"), tr("Add color"), tr("Remove color")};
    const QString tips[] = {tr("Click the image to center this range on that color"),
                            tr("Click the image to widen this range to include that color"),
                            tr("Click the image to narrow this range to exclude that color")};
    QList<QToolButton*> sampleButtons;
    for (int i = 0; i < 3; ++i) {
        auto* button = toolToggle(samplers, eyedropperIcon(i), names[i], tips[i]);
        samplerRow->addWidget(button);
        sampleButtons.append(button);
        const auto mode = modes[i];
        connect(button, &QToolButton::clicked, this, [this, mode] {
            const auto* edit = session_->adjustmentEdit();
            if (!edit) return;
            session_->setAdjustmentSampler(std::nullopt, edit->hueSample == mode ? std::nullopt : std::optional(mode), false);
        });
    }
    auto* separator = new QFrame(samplers);
    separator->setObjectName(QStringLiteral("Divider"));
    separator->setFixedSize(1, 16);
    samplerRow->addWidget(separator);
    top->addWidget(samplers);
    auto* targeted = toolToggle(this, Icons::get(Icon::TargetedAdjustment), tr("Targeted adjustment"),
                                tr("Targeted adjustment: drag on the image to change that color's saturation, or its hue with Ctrl held"));
    top->addWidget(targeted);
    body_->addLayout(top);
    connect(targeted, &QToolButton::clicked, this, [this] {
        const auto* edit = session_->adjustmentEdit();
        if (edit) session_->setAdjustmentSampler(std::nullopt, std::nullopt, !edit->hueTargeting);
    });
    connect(range, qOverload<int>(&QComboBox::currentIndexChanged), this,
            [this](int index) { update([index](AdjustmentSettings& s) { s.hueSaturation.range = ColorRange(index); }); });

    const auto rangeField = [](double RangeAdjustment::*member) {
        return [member](AdjustmentSettings& s) -> double& {
            return s.hueSaturation.adjustments[int(s.hueSaturation.range)].*member;
        };
    };
    AdjustmentSlider* hue = addSlider(body_, tr("Hue"), -180, 180, 0, QStringLiteral("°"), false, rangeField(&RangeAdjustment::hue));
    AdjustmentSlider* saturation = addSlider(body_, tr("Saturation"), -100, 100, 0, {}, false, rangeField(&RangeAdjustment::saturation));
    AdjustmentSlider* lightness = addSlider(body_, tr("Lightness"), -100, 100, 0, {}, false, rangeField(&RangeAdjustment::lightness));
    lightness->slider()->setTrack(TrackSlider::Track::Opposing, 0, Qt::black, Qt::white);
    for (AdjustmentSlider* slider : {hue, saturation, lightness}) slider->field()->setFixedWidth(token("size.adjust.hueField"));
    // A value typed and confirmed with Return applies the dialog, as OK does.
    for (AdjustmentSlider* slider : {hue, saturation, lightness})
        connect(slider->field(), &QLineEdit::returnPressed, this, [this] { accept(); });

    auto* spectrum = new SpectrumEditor(this);
    body_->addWidget(spectrum);
    connect(spectrum, &SpectrumEditor::bandEdited, this, [this](const HueBand& band) { update([&](AdjustmentSettings& s) { s.hueSaturation.setBand(band); }); });
    auto* invert = new QCheckBox(tr("Apply outside this range instead"), this);
    invert->setObjectName(QStringLiteral("HueInvertRange"));
    body_->addWidget(invert);
    connect(invert, &QCheckBox::toggled, this, [this](bool on) { update([on](AdjustmentSettings& s) { s.hueSaturation.invertRange = on; }); });

    auto* options = new QHBoxLayout;
    options->setSpacing(18);
    auto* colorize = new QCheckBox(tr("Colorize"), this);
    colorize->setObjectName(QStringLiteral("HueColorize"));
    options->addWidget(colorize);
    // Preview goes here, made by addFooter.
    auto* reset = new QPushButton(tr("Reset"), this);
    reset->setObjectName(QStringLiteral("AdjustmentReset"));
    options->addWidget(reset);
    options->addStretch(1);
    body_->addLayout(options);
    preview_ = new QCheckBox(tr("Preview"), this);
    preview_->setObjectName(QStringLiteral("AdjustmentPreview"));
    options->insertWidget(1, preview_);
    // Photoshop starts colorizing at hue 0, saturation 25.
    connect(colorize, &QCheckBox::toggled, this, [this](bool on) {
        update([on](AdjustmentSettings& s) { s.hueSaturation = on ? HueSaturationSettings::colorizeStart() : HueSaturationSettings(); });
    });
    connect(reset, &QPushButton::clicked, this, [this] {
        update([](AdjustmentSettings& s) {
            s.hueSaturation = s.hueSaturation.colorize ? HueSaturationSettings::colorizeStart() : HueSaturationSettings();
        });
    });

    syncs_.append([=, this](const AdjustmentSettings& s) {
        const HueSaturationSettings& hs = s.hueSaturation;
        const auto* edit = session_->adjustmentEdit();
        range->setCurrentIndex(int(hs.range));
        range->setEnabled(!hs.colorize);
        const bool showsSpectrum = hs.range != ColorRange::Master && !hs.colorize;
        samplers->setVisible(showsSpectrum);
        targeted->setVisible(!hs.colorize);
        for (int i = 0; i < sampleButtons.size(); ++i) sampleButtons[i]->setChecked(edit->hueSample == modes[i]);
        targeted->setChecked(edit->hueTargeting);
        spectrum->setVisible(showsSpectrum);
        invert->setVisible(showsSpectrum);
        invert->setChecked(hs.invertRange);
        colorize->setChecked(hs.colorize);
        hue->setRange(hs.colorize ? 0 : -180, hs.colorize ? 360 : 180);
        saturation->setRange(hs.colorize ? 0 : -100, 100);
        // The middle of the selected range; Master centers on red.
        const double rangeHue = hs.range == ColorRange::Master ? 0 : (int(hs.range) - 1) * 60;
        hue->slider()->setTrack(TrackSlider::Track::Spectrum, hs.colorize ? 180 : rangeHue);
        if (hs.colorize) saturation->slider()->setTrack(TrackSlider::Track::Saturation, hs.current().hue);
        else if (hs.range == ColorRange::Master) saturation->slider()->setTrack(TrackSlider::Track::Chroma);
        else saturation->slider()->setTrack(TrackSlider::Track::Saturation, rangeHue);
        // What a double-click puts back: Photoshop's colorize start, or no change.
        const RangeAdjustment start = hs.colorize ? HueSaturationSettings::colorizeStart().current() : RangeAdjustment();
        hue->setDefault(start.hue);
        saturation->setDefault(start.saturation);
        lightness->setDefault(start.lightness);
        spectrum->setSettings(hs);
        adjustSize();
    });
}

// MARK: - The other adjustments (FilterSheet.swift)

void AdjustmentPanel::buildFilter() {
    switch (kind_) {
    case AdjustmentKind::Exposure:
        addSlider(body_, tr("Exposure"), ExposureSettings::exposureMin, ExposureSettings::exposureMax, 2, {}, false,
                  [](AdjustmentSettings& s) -> double& { return s.exposure.exposure; });
        addSlider(body_, tr("Offset"), ExposureSettings::offsetMin, ExposureSettings::offsetMax, 4, {}, false,
                  [](AdjustmentSettings& s) -> double& { return s.exposure.offset; });
        addSlider(body_, tr("Gamma"), ExposureSettings::gammaMin, ExposureSettings::gammaMax, 2, {}, true,
                  [](AdjustmentSettings& s) -> double& { return s.exposure.gamma; });
        break;
    case AdjustmentKind::BlackWhite: {
        // Each slider says how bright that family of colors becomes, as Photoshop's do.
        const struct {
            const char* title;
            double BlackWhiteSettings::*member;
            double hue;
        } families[] = {{QT_TR_NOOP("Reds"), &BlackWhiteSettings::reds, 0},       {QT_TR_NOOP("Yellows"), &BlackWhiteSettings::yellows, 60},
                        {QT_TR_NOOP("Greens"), &BlackWhiteSettings::greens, 120}, {QT_TR_NOOP("Cyans"), &BlackWhiteSettings::cyans, 180},
                        {QT_TR_NOOP("Blues"), &BlackWhiteSettings::blues, 240},   {QT_TR_NOOP("Magentas"), &BlackWhiteSettings::magentas, 300}};
        for (const auto& family : families) {
            const auto member = family.member;
            AdjustmentSlider* slider = addSlider(body_, tr(family.title), BlackWhiteSettings::minimum, BlackWhiteSettings::maximum, 0,
                                                 QStringLiteral("%"), false, [member](AdjustmentSettings& s) -> double& { return s.blackWhite.*member; });
            slider->slider()->setTrack(TrackSlider::Track::Luminance, family.hue);
        }
        auto* tint = new QCheckBox(tr("Tint"), this);
        tint->setObjectName(QStringLiteral("BlackWhiteTint"));
        tint->setToolTip(tr("Color the result while keeping its tones, for a sepia or a cyanotype"));
        body_->addWidget(tint);
        connect(tint, &QCheckBox::toggled, this, [this](bool on) { update([on](AdjustmentSettings& s) { s.blackWhite.tint = on; }); });
        AdjustmentSlider* hue = addSlider(body_, tr("Hue"), 0, 360, 0, QStringLiteral("°"), false,
                                          [](AdjustmentSettings& s) -> double& { return s.blackWhite.tintHue; });
        AdjustmentSlider* saturation = addSlider(body_, tr("Saturation"), 0, 100, 0, QStringLiteral("%"), false,
                                                 [](AdjustmentSettings& s) -> double& { return s.blackWhite.tintSaturation; });
        syncs_.append([this, tint, hue, saturation](const AdjustmentSettings& s) {
            tint->setChecked(s.blackWhite.tint);
            hue->setVisible(s.blackWhite.tint);
            saturation->setVisible(s.blackWhite.tint);
            saturation->slider()->setTrack(TrackSlider::Track::Saturation, s.blackWhite.tintHue);
            adjustSize();
        });
        break;
    }
    case AdjustmentKind::ColorBalance: {
        const QColor cyan = QColor::fromRgbF(0.10f, 0.72f, 0.80f), red = QColor::fromRgbF(0.86f, 0.18f, 0.20f);
        const QColor magenta = QColor::fromRgbF(0.80f, 0.22f, 0.70f), green = QColor::fromRgbF(0.24f, 0.70f, 0.30f);
        const QColor yellow = QColor::fromRgbF(0.95f, 0.82f, 0.18f), blue = QColor::fromRgbF(0.22f, 0.40f, 0.92f);
        const std::pair<QColor, QColor> tracks[] = {{cyan, red}, {magenta, green}, {yellow, blue}};
        const char* pairs[] = {QT_TR_NOOP("Cyan / Red"), QT_TR_NOOP("Magenta / Green"), QT_TR_NOOP("Yellow / Blue")};
        const char* tones[] = {QT_TR_NOOP("Shadows"), QT_TR_NOOP("Midtones"), QT_TR_NOOP("Highlights")};
        for (int tone = 0; tone < 3; ++tone) {
            auto* heading = new QLabel(tr(tones[tone]), this);
            heading->setObjectName(QStringLiteral("AdjustmentHeading"));
            body_->addWidget(heading);
            for (int pair = 0; pair < 3; ++pair) {
                AdjustmentSlider* slider = addSlider(body_, tr(pairs[pair]), ColorBalanceSettings::minimum, ColorBalanceSettings::maximum, 0, {},
                                                     false, [tone, pair](AdjustmentSettings& s) -> double& {
                                                         auto& group = tone == 0 ? s.colorBalance.shadows
                                                             : tone == 1         ? s.colorBalance.midtones
                                                                                 : s.colorBalance.highlights;
                                                         return group[size_t(pair)];
                                                     });
                slider->slider()->setTrack(TrackSlider::Track::Opposing, 0, tracks[pair].first, tracks[pair].second);
            }
        }
        auto* preserve = new QCheckBox(tr("Preserve Luminosity"), this);
        preserve->setObjectName(QStringLiteral("ColorBalancePreserve"));
        preserve->setToolTip(tr("Put each pixel's brightness back afterwards, so only the color moves"));
        body_->addWidget(preserve);
        connect(preserve, &QCheckBox::toggled, this,
                [this](bool on) { update([on](AdjustmentSettings& s) { s.colorBalance.preserveLuminosity = on; }); });
        syncs_.append([preserve](const AdjustmentSettings& s) { preserve->setChecked(s.colorBalance.preserveLuminosity); });
        break;
    }
    case AdjustmentKind::GradientMap: {
        auto* bar = new GradientBar(this);
        body_->addWidget(bar);
        auto* swatches = new QHBoxLayout;
        swatches->setSpacing(20);
        QList<QToolButton*> buttons;
        for (int end = 0; end < 2; ++end) {
            const QString title = end == 0 ? tr("Shadows") : tr("Highlights");
            auto* pair = new QHBoxLayout;
            pair->setSpacing(8);
            auto* swatch = new QToolButton(this);
            swatch->setObjectName(QStringLiteral("AdjustmentSwatch"));
            swatch->setAccessibleName(tr("%1 color").arg(title));
            swatch->setToolTip(tr("Choose the %1 color").arg(title.toLower()));
            swatch->setFixedSize(token("size.adjust.swatch"), token("size.adjust.swatch"));
            pair->addWidget(swatch);
            pair->addWidget(new QLabel(title, this));
            swatches->addLayout(pair);
            buttons.append(swatch);
            connect(swatch, &QToolButton::clicked, this, [this, end, title] {
                const GradientMapSettings current = settings().gradientMap;
                const QColor picked = QColorDialog::getColor(end == 0 ? current.shadows : current.highlights, this, tr("%1 Color").arg(title));
                if (!picked.isValid()) return;
                update([&](AdjustmentSettings& s) { (end == 0 ? s.gradientMap.shadows : s.gradientMap.highlights) = picked.toRgb(); });
            });
        }
        swatches->addStretch(1);
        body_->addLayout(swatches);
        auto* reverse = new QCheckBox(tr("Reverse"), this);
        reverse->setObjectName(QStringLiteral("GradientMapReverse"));
        body_->addWidget(reverse);
        connect(reverse, &QCheckBox::toggled, this, [this](bool on) { update([on](AdjustmentSettings& s) { s.gradientMap.reversed = on; }); });
        syncs_.append([bar, buttons, reverse](const AdjustmentSettings& s) {
            const auto [dark, light] = s.gradientMap.ends();
            bar->setColors(dark, light);
            setSwatch(buttons[0], s.gradientMap.shadows);
            setSwatch(buttons[1], s.gradientMap.highlights);
            reverse->setChecked(s.gradientMap.reversed);
        });
        break;
    }
    case AdjustmentKind::Grain:
        addSlider(body_, tr("Amount"), GrainSettings::amountMin, GrainSettings::amountMax, 0, {}, false,
                  [](AdjustmentSettings& s) -> double& { return s.grain.amount; });
        addSlider(body_, tr("Size"), GrainSettings::sizeMin, GrainSettings::sizeMax, 1, tr("px"), true,
                  [](AdjustmentSettings& s) -> double& { return s.grain.size; });
        addSlider(body_, tr("Roughness"), GrainSettings::roughnessMin, GrainSettings::roughnessMax, 0, {}, false,
                  [](AdjustmentSettings& s) -> double& { return s.grain.roughness; });
        break;
    // The Filter menu's (FilterSheet.swift).
    case AdjustmentKind::GaussianBlur: {
        addSlider(body_, tr("Radius"), 0.1, 250, 1, tr("px"), true, [](AdjustmentSettings& s) -> double& { return s.filter.radius; });
        // Not on an adjustment layer, which has no outline of its own (LayerAdjustment keeps only the radius).
        const auto* edit = session_->adjustmentEdit();
        if (edit && edit->layerEdit) break;
        auto* preserve = new QCheckBox(tr("Preserve Transparency"), this);
        preserve->setObjectName(QStringLiteral("FilterPreserveTransparency"));
        preserve->setToolTip(tr("Blur only the colors, keeping the layer's outline and transparency as they are"));
        body_->addWidget(preserve);
        connect(preserve, &QCheckBox::toggled, this,
                [this](bool on) { update([on](AdjustmentSettings& s) { s.filter.preserveTransparency = on; }); });
        syncs_.append([preserve](const AdjustmentSettings& s) { preserve->setChecked(s.filter.preserveTransparency); });
        break;
    }
    case AdjustmentKind::MotionBlur:
        addSlider(body_, tr("Angle"), -90, 90, 0, QStringLiteral("°"), false, [](AdjustmentSettings& s) -> double& { return s.filter.angle; });
        addSlider(body_, tr("Distance"), 1, 2000, 0, tr("px"), true, [](AdjustmentSettings& s) -> double& { return s.filter.distance; });
        break;
    case AdjustmentKind::AddNoise: {
        addSlider(body_, tr("Amount"), 0.1, 400, 1, QStringLiteral("%"), true, [](AdjustmentSettings& s) -> double& { return s.filter.amount; });
        auto* row = new QHBoxLayout;
        row->setSpacing(10);
        row->addWidget(new QLabel(tr("Distribution"), this));
        auto* distribution = new SegmentedControl({tr("Uniform"), tr("Gaussian")}, this);
        distribution->setObjectName(QStringLiteral("NoiseDistribution"));
        row->addWidget(distribution);
        row->addStretch(1);
        body_->addLayout(row);
        connect(distribution, &SegmentedControl::picked, this,
                [this](int index) { update([index](AdjustmentSettings& s) { s.filter.gaussian = index == 1; }); });
        auto* mono = new QCheckBox(tr("Monochromatic"), this);
        mono->setObjectName(QStringLiteral("NoiseMonochromatic"));
        body_->addWidget(mono);
        connect(mono, &QCheckBox::toggled, this, [this](bool on) { update([on](AdjustmentSettings& s) { s.filter.monochromatic = on; }); });
        syncs_.append([distribution, mono](const AdjustmentSettings& s) {
            distribution->setCurrent(s.filter.gaussian ? 1 : 0);
            mono->setChecked(s.filter.monochromatic);
        });
        break;
    }
    case AdjustmentKind::Vignette: {
        auto* row = new QHBoxLayout;
        row->addWidget(new QLabel(tr("Color"), this));
        row->addStretch(1);
        auto* swatch = new QToolButton(this);
        swatch->setObjectName(QStringLiteral("AdjustmentSwatch"));
        swatch->setAccessibleName(tr("Vignette color"));
        swatch->setToolTip(tr("Choose the vignette color"));
        swatch->setFixedSize(token("size.adjust.swatch"), token("size.adjust.swatch"));
        row->addWidget(swatch);
        body_->addLayout(row);
        connect(swatch, &QToolButton::clicked, this, [this] {
            const QColor picked = QColorDialog::getColor(settings().filter.vignetteColor, this, tr("Vignette Color"));
            if (picked.isValid()) update([&](AdjustmentSettings& s) { s.filter.vignetteColor = picked.toRgb(); });
        });
        syncs_.append([swatch](const AdjustmentSettings& s) { setSwatch(swatch, s.filter.vignetteColor); });
        addSlider(body_, tr("Amount"), 0, 100, 0, QStringLiteral("%"), false, [](AdjustmentSettings& s) -> double& { return s.filter.vignetteAmount; })
            ->setToolTip(tr("Blend the chosen color into the edges while keeping the center unchanged"));
        addSlider(body_, tr("Midpoint"), 0, 100, 0, QStringLiteral("%"), false,
                  [](AdjustmentSettings& s) -> double& { return s.filter.vignetteMidpoint; });
        addSlider(body_, tr("Roundness"), -100, 100, 0, {}, false, [](AdjustmentSettings& s) -> double& { return s.filter.vignetteRoundness; });
        addSlider(body_, tr("Feather"), 0, 100, 0, QStringLiteral("%"), false, [](AdjustmentSettings& s) -> double& { return s.filter.vignetteFeather; });
        addSlider(body_, tr("Highlights"), 0, 100, 0, QStringLiteral("%"), false,
                  [](AdjustmentSettings& s) -> double& { return s.filter.vignetteHighlights; })
            ->setToolTip(tr("Protect bright areas near the edge"));
        break;
    }
    case AdjustmentKind::Sharpen:
        addSlider(body_, tr("Amount"), 0, 300, 0, QStringLiteral("%"), false, [](AdjustmentSettings& s) -> double& { return s.filter.sharpenAmount; })
            ->setToolTip(tr("How strongly edges and fine detail are brought out"));
        addSlider(body_, tr("Radius"), 0.1, 20, 1, tr("px"), true, [](AdjustmentSettings& s) -> double& { return s.filter.sharpenRadius; })
            ->setToolTip(tr("How fine the detail it sharpens: small for crisp texture, larger for a punchier look"));
        break;
    case AdjustmentKind::BloomGlow:
        addSlider(body_, tr("Amount"), 0, 100, 0, QStringLiteral("%"), false, [](AdjustmentSettings& s) -> double& { return s.filter.bloomAmount; });
        addSlider(body_, tr("Radius"), 1, 150, 0, tr("px"), true, [](AdjustmentSettings& s) -> double& { return s.filter.bloomRadius; });
        break;
    case AdjustmentKind::TonalContrast:
        addSlider(body_, tr("Amount"), 0, 100, 0, QStringLiteral("%"), false, [](AdjustmentSettings& s) -> double& { return s.filter.tonalAmount; });
        addSlider(body_, tr("Shadows"), -100, 100, 0, QStringLiteral("%"), false, [](AdjustmentSettings& s) -> double& { return s.filter.tonalShadows; });
        addSlider(body_, tr("Midtones"), -100, 100, 0, QStringLiteral("%"), false,
                  [](AdjustmentSettings& s) -> double& { return s.filter.tonalMidtones; });
        addSlider(body_, tr("Highlights"), -100, 100, 0, QStringLiteral("%"), false,
                  [](AdjustmentSettings& s) -> double& { return s.filter.tonalHighlights; });
        addSlider(body_, tr("Radius"), 1, 100, 0, tr("px"), true, [](AdjustmentSettings& s) -> double& { return s.filter.tonalRadius; });
        break;
    case AdjustmentKind::ReduceNoise:
        addSlider(body_, tr("Strength"), 0, 100, 0, QStringLiteral("%"), false,
                  [](AdjustmentSettings& s) -> double& { return s.filter.reduceNoiseLuminance; })
            ->setToolTip(tr("How much grain is smoothed from the picture's brightness"));
        addSlider(body_, tr("Preserve Details"), 0, 100, 0, QStringLiteral("%"), false,
                  [](AdjustmentSettings& s) -> double& { return s.filter.reduceNoiseDetail; })
            ->setToolTip(tr("How much fine texture and edges are kept while the grain is smoothed"));
        addSlider(body_, tr("Color Noise"), 0, 100, 0, QStringLiteral("%"), false,
                  [](AdjustmentSettings& s) -> double& { return s.filter.reduceNoiseColor; })
            ->setToolTip(tr("How much colored speckle is smoothed into the colors around it"));
        break;
    case AdjustmentKind::ContentAwareFill: {
        body_->addWidget(caption(this, tr("Fill the selection using surrounding pixels from this layer.")));
        break;
    }
    case AdjustmentKind::RemoveBackground: buildRemoveBackground(); break;
    case AdjustmentKind::LensCorrection:
        addSlider(body_, tr("Remove Distortion"), -100, 100, 0, {}, false, [](AdjustmentSettings& s) -> double& { return s.filter.distortion; });
        body_->addWidget(caption(this, tr("Positive straightens lines that bow outward (barrel); negative, lines that bow inward (pincushion).")));
        break;
    case AdjustmentKind::ProgressiveBlur: {
        body_->addWidget(caption(this, tr("Click and drag two points on canvas")));
        SegmentedControl* shape = addShape(tr("Linear blurs along the line; Radial keeps the start sharp and blurs outwards"),
                                           [](AdjustmentSettings& s, bool radial) { s.filter.progressiveRadial = radial; });
        addSlider(body_, tr("From"), 0, 250, 1, tr("px"), false, [](AdjustmentSettings& s) -> double& { return s.filter.progressiveFrom; })
            ->setToolTip(tr("The blur where the line starts"));
        addSlider(body_, tr("To"), 0, 250, 1, tr("px"), false, [](AdjustmentSettings& s) -> double& { return s.filter.progressiveTo; })
            ->setToolTip(tr("The blur where the line ends, and past it"));
        auto* invert = new QCheckBox(tr("Invert"), this);
        invert->setObjectName(QStringLiteral("ProgressiveInvert"));
        invert->setToolTip(tr("Swap From and To: blur the start and sharpen toward the end"));
        body_->addWidget(invert);
        connect(invert, &QCheckBox::toggled, this, [this](bool on) { update([on](AdjustmentSettings& s) { s.filter.progressiveInverted = on; }); });
        syncs_.append([shape, invert](const AdjustmentSettings& s) {
            shape->setCurrent(s.filter.progressiveRadial ? 1 : 0);
            invert->setChecked(s.filter.progressiveInverted);
        });
        break;
    }
    case AdjustmentKind::RGBSplit: {
        SegmentedControl* shape = addShape(tr("Linear splits along one direction; Radial splits outwards from a center, sharp there"),
                                           [](AdjustmentSettings& s, bool radial) { s.filter.rgbSplitRadial = radial; });
        QLabel* hint = caption(this, tr("Click or drag on the canvas to move the center"));
        body_->addWidget(hint);
        addSlider(body_, tr("Distance"), 0, 200, 0, tr("px"), false, [](AdjustmentSettings& s) -> double& { return s.filter.rgbSplitDistance; })
            ->setToolTip(tr("How far the colors spread apart, red one way and blue the other"));
        addSlider(body_, tr("Blur"), 0, 400, 0, tr("px"), false, [](AdjustmentSettings& s) -> double& { return s.filter.rgbSplitBlur; })
            ->setToolTip(tr("Smear the split into streaks along its direction"));
        AdjustmentSlider* angle = addSlider(body_, tr("Angle"), -180, 180, 0, QStringLiteral("°"), false,
                                            [](AdjustmentSettings& s) -> double& { return s.filter.rgbSplitAngle; });
        angle->setToolTip(tr("Which way the colors spread"));
        syncs_.append([this, shape, hint, angle](const AdjustmentSettings& s) {
            shape->setCurrent(s.filter.rgbSplitRadial ? 1 : 0);
            hint->setVisible(s.filter.rgbSplitRadial);
            angle->setVisible(!s.filter.rgbSplitRadial);
            adjustSize();
        });
        break;
    }
    case AdjustmentKind::Dither: buildDither(); break;
    case AdjustmentKind::LensEffects: buildLensEffects(); break;
    case AdjustmentKind::RimLight: buildRimLight(); break;
    case AdjustmentKind::VolumetricLight: buildVolumetricLight(); break;
    case AdjustmentKind::Scanlines: buildScanlines(); break;
    default:
        break;
    }
}

// Shape: Linear or Radial, for Progressive Blur and RGB Split.
SegmentedControl* AdjustmentPanel::addShape(const QString& tip, std::function<void(AdjustmentSettings&, bool)> set) {
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    row->addWidget(new QLabel(tr("Shape"), this));
    auto* shape = new SegmentedControl({tr("Linear"), tr("Radial")}, this);
    shape->setObjectName(QStringLiteral("FilterShape"));
    shape->setToolTip(tip);
    row->addWidget(shape);
    row->addStretch(1);
    body_->addLayout(row);
    connect(shape, &SegmentedControl::picked, this, [this, set](int index) { update([&](AdjustmentSettings& s) { set(s, index == 1); }); });
    return shape;
}

// A menu row: its title, then the choices.
QComboBox* AdjustmentPanel::addChoice(const QString& title, const QStringList& choices, const QList<int>& separatorsBefore) {
    auto* row = new QHBoxLayout;
    row->setSpacing(10);
    auto* label = new QLabel(title, this);
    row->addWidget(label);
    auto* combo = new QComboBox(this);
    combo->setAccessibleName(title);
    for (int i = 0; i < choices.size(); ++i) {
        if (separatorsBefore.contains(i)) combo->insertSeparator(combo->count());
        combo->addItem(choices[i], i);
    }
    combo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    row->addWidget(combo);
    row->addStretch(1);
    body_->addLayout(row);
    // Hidden with its row.
    combo->setProperty("rowLabel", QVariant::fromValue(static_cast<QObject*>(label)));
    return combo;
}

// The Dark and Light swatches of Two Colors, shared by Dither and Scanlines.
QWidget* AdjustmentPanel::addColorPair() {
    auto* holder = new QWidget(this);
    auto* row = new QHBoxLayout(holder);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    const bool dither = kind_ == AdjustmentKind::Dither;
    QList<QToolButton*> swatches;
    for (int end = 0; end < 2; ++end) {
        const QString title = end == 0 ? tr("Dark") : tr("Light");
        row->addWidget(new QLabel(title, holder));
        auto* swatch = new QToolButton(holder);
        swatch->setObjectName(QStringLiteral("AdjustmentSwatch"));
        swatch->setAccessibleName(tr("%1 color").arg(title));
        swatch->setToolTip(end == 0 ? (dither ? tr("Choose the dark color") : tr("Choose the screen's color"))
                                    : (dither ? tr("Choose the light color") : tr("Choose the lines' color")));
        swatch->setFixedSize(token("size.adjust.swatch"), token("size.adjust.swatch"));
        row->addWidget(swatch);
        if (end == 0) row->addSpacing(10);
        swatches.append(swatch);
        connect(swatch, &QToolButton::clicked, this, [this, end, title, dither] {
            const AdjustmentSettings now = settings();
            const QColor current = dither ? (end == 0 ? now.filter.dither.dark : now.filter.dither.light)
                                          : (end == 0 ? now.filter.scanlines.dark : now.filter.scanlines.light);
            const QColor picked = QColorDialog::getColor(current, this, tr("%1 Color").arg(title));
            if (!picked.isValid()) return;
            update([&](AdjustmentSettings& s) {
                if (dither) (end == 0 ? s.filter.dither.dark : s.filter.dither.light) = picked.toRgb();
                else (end == 0 ? s.filter.scanlines.dark : s.filter.scanlines.light) = picked.toRgb();
            });
        });
    }
    row->addStretch(1);
    body_->addWidget(holder);
    syncs_.append([swatches, dither](const AdjustmentSettings& s) {
        setSwatch(swatches[0], dither ? s.filter.dither.dark : s.filter.scanlines.dark);
        setSwatch(swatches[1], dither ? s.filter.dither.light : s.filter.scanlines.light);
    });
    return holder;
}

// MARK: - Dither (FilterSheet.swift ditherControls)

void AdjustmentPanel::buildDither() {
    QStringList styles;
    for (int i = 0; i <= int(DitherStyle::Ascii); ++i) styles << ditherStyleName(DitherStyle(i));
    QComboBox* style = addChoice(tr("Style"), styles, {2, 5, 8});
    style->setObjectName(QStringLiteral("DitherStyle"));
    connect(style, &QComboBox::activated, this, [this, style](int) {
        const int value = style->currentData().toInt();
        update([value](AdjustmentSettings& s) { s.filter.dither.style = DitherStyle(value); });
    });
    AdjustmentSlider* pixelSize = addSlider(body_, tr("Pixel Size"), DitherSettings::pixelSizeMin, DitherSettings::pixelSizeMax, 0, tr("px"), false,
                                            [](AdjustmentSettings& s) -> double& { return s.filter.dither.pixelSize; });
    pixelSize->setToolTip(tr("Make each dithered pixel this many pixels across, for a chunky old-screen look"));
    AdjustmentSlider* textSize = addSlider(body_, tr("Text Size"), DitherSettings::textSizeMin, DitherSettings::textSizeMax, 0, tr("px"), false,
                                           [](AdjustmentSettings& s) -> double& { return s.filter.dither.textSize; });
    textSize->setToolTip(tr("The height of each line of characters"));
    AdjustmentSlider* cellSize = addSlider(body_, tr("Cell Size"), DitherSettings::cellSizeMin, DitherSettings::cellSizeMax, 0, tr("px"), false,
                                           [](AdjustmentSettings& s) -> double& { return s.filter.dither.cellSize; });
    AdjustmentSlider* angle = addSlider(body_, tr("Angle"), -90, 90, 0, QStringLiteral("°"), false,
                                        [](AdjustmentSettings& s) -> double& { return s.filter.dither.angle; });
    auto* charactersRow = new QWidget(this);
    auto* charactersLayout = new QHBoxLayout(charactersRow);
    charactersLayout->setContentsMargins(0, 0, 0, 0);
    charactersLayout->setSpacing(10);
    charactersLayout->addWidget(new QLabel(tr("Characters"), charactersRow));
    auto* characters = new QLineEdit(charactersRow);
    characters->setObjectName(QStringLiteral("DitherCharacters"));
    characters->setAccessibleName(tr("Characters"));
    characters->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    charactersRow->setToolTip(tr("The characters to draw with, in any order: each spot gets the one whose ink best matches its tone"));
    charactersLayout->addWidget(characters, 1);
    body_->addWidget(charactersRow);
    connect(characters, &QLineEdit::textEdited, this,
            [this](const QString& text) { update([&](AdjustmentSettings& s) { s.filter.dither.characters = text; }); });
    AdjustmentSlider* tones = addSlider(body_, tr("Tones"), DitherSettings::levelsMin, DitherSettings::levelsMax, 0, {}, false,
                                        [](AdjustmentSettings& s) -> double& { return s.filter.dither.levels; });
    tones->setToolTip(tr("Tones per channel: 2 is pure black and white"));
    AdjustmentSlider* diffusion = addSlider(body_, tr("Diffusion"), 0, 100, 0, QStringLiteral("%"), false,
                                            [](AdjustmentSettings& s) -> double& { return s.filter.dither.diffusion; });
    diffusion->setToolTip(tr("How much of each pixel's error spreads to its neighbors. Less gives flatter areas"));
    addSlider(body_, tr("Density"), -100, 100, 0, {}, false, [](AdjustmentSettings& s) -> double& { return s.filter.dither.density; })
        ->setToolTip(tr("More ink (darker) or less before dithering"));
    addSlider(body_, tr("Contrast"), -100, 100, 0, {}, false, [](AdjustmentSettings& s) -> double& { return s.filter.dither.contrast; });
    QStringList colorChoices;
    for (int i = 0; i <= int(DitherColors::Original); ++i) colorChoices << ditherColorsName(DitherColors(i));
    QComboBox* colors = addChoice(tr("Colors"), colorChoices);
    colors->setObjectName(QStringLiteral("DitherColors"));
    connect(colors, &QComboBox::activated, this,
            [this](int index) { update([index](AdjustmentSettings& s) { s.filter.dither.colors = DitherColors(index); }); });
    QWidget* pair = addColorPair();
    QComboBox* shape = addChoice(tr("Pixel Shape"), {tr("Square"), tr("Dot")});
    shape->setObjectName(QStringLiteral("DitherPixelShape"));
    shape->setToolTip(tr("Draw each chunky pixel as a solid square, or as a round dot like a dot-matrix screen"));
    connect(shape, &QComboBox::activated, this,
            [this](int index) { update([index](AdjustmentSettings& s) { s.filter.dither.pixelShape = DitherPixelShape(index); }); });
    auto* lightOnDark = new QCheckBox(tr("Light on Dark"), this);
    lightOnDark->setObjectName(QStringLiteral("DitherLightOnDark"));
    lightOnDark->setToolTip(tr("Draw the marks for the light tones on the dark color, like a glowing screen"));
    body_->addWidget(lightOnDark);
    connect(lightOnDark, &QCheckBox::toggled, this,
            [this](bool on) { update([on](AdjustmentSettings& s) { s.filter.dither.lightOnDark = on; }); });
    const auto showRow = [](QComboBox* combo, bool shown) {
        combo->setVisible(shown);
        if (auto* label = qobject_cast<QWidget*>(combo->property("rowLabel").value<QObject*>())) label->setVisible(shown);
    };
    syncs_.append([=, this](const AdjustmentSettings& all) {
        const DitherSettings& d = all.filter.dither;
        style->setCurrentIndex(style->findData(int(d.style)));
        pixelSize->setVisible(d.usesPixelSize());
        textSize->setVisible(d.style == DitherStyle::Ascii);
        cellSize->setVisible(d.isHalftone());
        angle->setVisible(d.isHalftone());
        charactersRow->setVisible(d.style == DitherStyle::Ascii);
        if (characters->text() != d.characters) characters->setText(d.characters);
        tones->setVisible(d.hasTones());
        diffusion->setVisible(d.diffuses());
        colors->setCurrentIndex(int(d.colors));
        pair->setVisible(d.colors == DitherColors::TwoColors);
        showRow(shape, d.pixelSize > 1 && d.usesPixelSize());
        shape->setCurrentIndex(int(d.pixelShape));
        lightOnDark->setVisible(d.drawsMarks());
        lightOnDark->setChecked(d.lightOnDark);
        adjustSize();
    });
}

// MARK: - Lens Effects (FilterSheet.swift lensEffectsControls)

QWidget* AdjustmentPanel::addSegments(const QString& title, const QStringList& choices, const QString& tip,
                                      std::function<void(AdjustmentSettings&, int)> set, SegmentedControl** control) {
    auto* row = new QWidget(this);
    auto* layout = new QHBoxLayout(row);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    layout->addWidget(new QLabel(title, row));
    auto* segments = new SegmentedControl(choices, row);
    segments->setToolTip(tip);
    segments->setAccessibleName(title);
    layout->addWidget(segments);
    layout->addStretch(1);
    body_->addWidget(row);
    connect(segments, &SegmentedControl::picked, this, [this, set](int index) { update([&](AdjustmentSettings& s) { set(s, index); }); });
    *control = segments;
    return row;
}

void AdjustmentPanel::buildLensEffects() {
    QStringList effects;
    for (int i = 0; i <= int(LensEffect::Bokeh); ++i) effects << tr(qPrintable(lensEffectName(LensEffect(i))));
    QComboBox* effect = addChoice(tr("Effect"), effects);
    effect->setObjectName(QStringLiteral("LensEffect"));
    connect(effect, &QComboBox::activated, this,
            [this](int index) { update([index](AdjustmentSettings& s) { s.filter.lens.effect = LensEffect(index); }); });
    struct Row {
        LensEffect effect;
        AdjustmentSlider* slider;
    };
    QList<Row> sliders;
    const auto slider = [&](LensEffect shownFor, const QString& title, double minimum, double maximum, const QString& unit, double LensEffectSettings::*member,
                            const QString& tip = {}, int decimals = 0) {
        AdjustmentSlider* s = addSlider(body_, title, minimum, maximum, decimals, unit, false,
                                        [member](AdjustmentSettings& all) -> double& { return all.filter.lens.*member; });
        if (!tip.isEmpty()) s->setToolTip(tip);
        sliders.append({shownFor, s});
        return s;
    };
    const QString percent = QStringLiteral("%"), degrees = QStringLiteral("°");
    using L = LensEffectSettings;
    slider(LensEffect::AnamorphicFlare, tr("Amount"), 0, 100, percent, &L::flareAmount);
    slider(LensEffect::AnamorphicFlare, tr("Length"), 1, 100, percent, &L::flareLength, tr("How far the streaks reach across the picture"));
    slider(LensEffect::AnamorphicFlare, tr("Threshold"), 50, 100, percent, &L::threshold,
           tr("How bright a light has to be to flare; near 100, only the biggest, brightest spots"));
    slider(LensEffect::AnamorphicFlare, tr("Blue"), 0, 100, percent, &L::flareBlue,
           tr("How far the lens's coatings turn each streak blue along its length; none keeps the light's own color"));
    slider(LensEffect::Starburst, tr("Amount"), 0, 100, percent, &L::starAmount);
    slider(LensEffect::Starburst, tr("Length"), 2, 40, percent, &L::starLength, tr("How far the spikes reach"));
    slider(LensEffect::Starburst, tr("Threshold"), 50, 100, percent, &L::threshold,
           tr("How bright a light has to be to sparkle; near 100, only the biggest, brightest spots"));
    slider(LensEffect::Starburst, tr("Angle"), -180, 180, degrees, &L::starAngle);
    QStringList pointChoices;
    for (int points : LensEffectSettings::starPointChoices) pointChoices << QString::number(points);
    SegmentedControl* points = nullptr;
    QWidget* pointsRow = addSegments(tr("Points"), pointChoices, tr("How many spikes each light has, as the lens's aperture blades make them"),
                                     [](AdjustmentSettings& s, int index) { s.filter.lens.starPoints = LensEffectSettings::starPointChoices[size_t(index)]; },
                                     &points);
    points->setObjectName(QStringLiteral("StarPoints"));
    slider(LensEffect::Mist, tr("Strength"), 0, 100, percent, &L::mistStrength,
           tr("How much light scatters: a soft halo around bright areas, and gently lifted shadows"));
    slider(LensEffect::Mist, tr("Size"), 0, 100, percent, &L::mistSize, tr("How far the light spreads"));
    slider(LensEffect::Prism, tr("Amount"), 0, 100, percent, &L::prismAmount);
    slider(LensEffect::Prism, tr("Copies"), 1, 8, {}, &L::prismCopies, tr("How many times the picture echoes, each fainter"));
    slider(LensEffect::Prism, tr("Offset"), 0, 50, percent, &L::prismOffset, tr("How far apart the copies are"));
    slider(LensEffect::Prism, tr("Angle"), -180, 180, degrees, &L::prismAngle, tr("Which way the copies step"));
    slider(LensEffect::Prism, tr("Blur"), 0, 100, percent, &L::prismBlur, tr("Soften the copies, more the farther they're pushed"));
    slider(LensEffect::Prism, tr("Fringe"), 0, 100, percent, &L::prismFringe,
           tr("Split each copy's red and blue apart, as glass does; 0 keeps the copies crisp"));
    SegmentedControl* direction = nullptr;
    QWidget* directionRow = addSegments(tr("Direction"), {tr("One Way"), tr("Both Ways")}, tr("Copies to one side of the picture, or out to both"),
                                        [](AdjustmentSettings& s, int index) { s.filter.lens.prismBothWays = index == 1; }, &direction);
    direction->setObjectName(QStringLiteral("PrismDirection"));
    slider(LensEffect::Bokeh, tr("Size"), LensEffectSettings::bokehSizeMin, LensEffectSettings::bokehSizeMax, percent, &L::bokehRadius,
           tr("How far out of focus: the size of each disc"), 1);
    slider(LensEffect::Bokeh, tr("Brightness"), 0, 100, percent, &L::bokehBrightness, tr("How brightly lights open into discs"));
    slider(LensEffect::Bokeh, tr("Ring"), 0, 100, percent, &L::bokehRing, tr("Light gathered at each disc's rim, as some lenses draw it"));
    QStringList shapes;
    for (int i = 0; i <= int(BokehShape::CatsEye); ++i) shapes << tr(qPrintable(bokehShapeName(BokehShape(i))));
    QComboBox* shape = addChoice(tr("Shape"), shapes);
    shape->setObjectName(QStringLiteral("BokehShape"));
    shape->setToolTip(tr("The aperture's shape: round wide open, a hexagon of blades, an anamorphic oval, or a cat's eye toward the edges"));
    connect(shape, &QComboBox::activated, this,
            [this](int index) { update([index](AdjustmentSettings& s) { s.filter.lens.bokehShape = BokehShape(index); }); });
    syncs_.append([=, this](const AdjustmentSettings& all) {
        const LensEffectSettings& l = all.filter.lens;
        effect->setCurrentIndex(int(l.effect));
        for (const Row& row : sliders) row.slider->setVisible(row.effect == l.effect);
        pointsRow->setVisible(l.effect == LensEffect::Starburst);
        const auto found = std::find(LensEffectSettings::starPointChoices.begin(), LensEffectSettings::starPointChoices.end(), l.starPoints);
        points->setCurrent(int(found - LensEffectSettings::starPointChoices.begin()));
        directionRow->setVisible(l.effect == LensEffect::Prism);
        direction->setCurrent(l.prismBothWays ? 1 : 0);
        const bool bokeh = l.effect == LensEffect::Bokeh;
        shape->setVisible(bokeh);
        if (auto* label = qobject_cast<QWidget*>(shape->property("rowLabel").value<QObject*>())) label->setVisible(bokeh);
        shape->setCurrentIndex(int(l.bokehShape));
        adjustSize();
    });
}

// MARK: - Rim Light and Volumetric Light (FilterSheet.swift rimLightControls, volumetricLightControls)

QToolButton* AdjustmentPanel::addSwatch(QBoxLayout* row, const QString& name, const QString& tip,
                                        std::function<QColor(const AdjustmentSettings&)> get, std::function<void(AdjustmentSettings&, QColor)> set) {
    auto* swatch = new QToolButton(this);
    swatch->setObjectName(QStringLiteral("AdjustmentSwatch"));
    swatch->setAccessibleName(name);
    swatch->setToolTip(tip);
    swatch->setFixedSize(token("size.adjust.swatch"), token("size.adjust.swatch"));
    row->addWidget(swatch);
    connect(swatch, &QToolButton::clicked, this, [this, name, get, set] {
        const QColor picked = QColorDialog::getColor(get(settings()), this, name);
        if (picked.isValid()) update([&](AdjustmentSettings& s) { set(s, picked.toRgb()); });
    });
    syncs_.append([swatch, get](const AdjustmentSettings& s) { setSwatch(swatch, get(s)); });
    return swatch;
}

void AdjustmentPanel::buildRimLight() {
    addSlider(body_, tr("Glow"), 0, 100, 0, QStringLiteral("%"), false, [](AdjustmentSettings& s) -> double& { return s.filter.rimLight.glow; })
        ->setToolTip(tr("Let the lights glow in the air around the subject, blending them into the background"));
    // Each light's controls, shown for as many lights as there are.
    QList<QWidget*> groups;
    for (int index = 0; index < RimLightSettings::maximumLights; ++index) {
        auto* group = new QWidget(this);
        group->setObjectName(QStringLiteral("RimLight%1").arg(index + 1));
        auto* layout = new QVBoxLayout(group);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(token("size.adjust.spacing"));
        auto* rule = new QFrame(group);
        rule->setFrameShape(QFrame::HLine);
        layout->addWidget(rule);
        auto* header = new QHBoxLayout;
        auto* title = new QLabel(tr("Light %1").arg(index + 1), group);
        QFont bold = title->font();
        bold.setBold(true);
        title->setFont(bold);
        header->addWidget(title);
        header->addStretch(1);
        const auto lightAt = [index](const AdjustmentSettings& s) {
            return size_t(index) < s.filter.rimLight.lights.size() ? s.filter.rimLight.lights[size_t(index)] : RimLight();
        };
        addSwatch(header, tr("Light %1 Color").arg(index + 1), tr("Choose this light's color"), [lightAt](const AdjustmentSettings& s) { return lightAt(s).color; },
                  [index](AdjustmentSettings& s, QColor color) {
                      if (size_t(index) < s.filter.rimLight.lights.size()) s.filter.rimLight.lights[size_t(index)].color = color;
                  });
        auto* remove = new QToolButton(group);
        remove->setObjectName(QStringLiteral("RemoveRimLight"));
        remove->setIcon(Icons::get(Icon::Close));
        remove->setToolTip(tr("Remove this light"));
        remove->setAccessibleName(tr("Remove Light %1").arg(index + 1));
        header->addWidget(remove);
        connect(remove, &QToolButton::clicked, this, [this, index] {
            update([index](AdjustmentSettings& s) {
                auto& lights = s.filter.rimLight.lights;
                if (lights.size() > 1 && size_t(index) < lights.size()) lights.erase(lights.begin() + index);
            });
        });
        layout->addLayout(header);
        const auto field = [index](double RimLight::*member) {
            return [index, member](AdjustmentSettings& s) -> double& {
                static double unused = 0;
                auto& lights = s.filter.rimLight.lights;
                return size_t(index) < lights.size() ? lights[size_t(index)].*member : unused;
            };
        };
        addSlider(layout, tr("Angle"), -180, 180, 0, QStringLiteral("°"), false, field(&RimLight::angle))
            ->setToolTip(tr("Where the light comes from, behind the subject: 0° from the right, 90° from above"));
        addSlider(layout, tr("Strength"), 0, 100, 0, QStringLiteral("%"), false, field(&RimLight::strength));
        addSlider(layout, tr("Width"), 0, 100, 0, QStringLiteral("%"), false, field(&RimLight::width))
            ->setToolTip(tr("How far the light wraps around the subject's edges"));
        addSlider(layout, tr("Choke"), 0, 100, 0, QStringLiteral("%"), false, field(&RimLight::choke))
            ->setToolTip(tr("How the light ends on the inside: low feathers it off softly from the edge, high holds it bright and ends it crisply"));
        body_->addWidget(group);
        groups.append(group);
        syncs_.append([remove](const AdjustmentSettings& s) { remove->setVisible(s.filter.rimLight.lights.size() > 1); });
    }
    auto* add = new QPushButton(tr("Add Light"), this);
    add->setObjectName(QStringLiteral("AddRimLight"));
    add->setToolTip(tr("Light the subject from another side as well"));
    body_->addWidget(add, 0, Qt::AlignLeft);
    connect(add, &QPushButton::clicked, this, [this] {
        update([](AdjustmentSettings& s) {
            auto& rim = s.filter.rimLight;
            if (int(rim.lights.size()) < RimLightSettings::maximumLights) rim.lights.push_back(rim.nextLight());
        });
    });
    syncs_.append([this, groups, add](const AdjustmentSettings& s) {
        const int count = int(s.filter.rimLight.lights.size());
        for (int i = 0; i < groups.size(); ++i) groups[i]->setVisible(i < count);
        add->setVisible(count < RimLightSettings::maximumLights);
        adjustSize();
    });
}

void AdjustmentPanel::buildVolumetricLight() {
    auto* row = new QHBoxLayout;
    row->addWidget(caption(this, tr("Click or drag on the canvas to move the light")), 1);
    addSwatch(row, tr("Light Color"), tr("Choose the light's color"), [](const AdjustmentSettings& s) { return s.filter.volumetric.color; },
              [](AdjustmentSettings& s, QColor color) { s.filter.volumetric.color = color; });
    body_->addLayout(row);
    const auto slider = [this](const QString& title, double VolumetricLightSettings::*member, const QString& tip) {
        AdjustmentSlider* s = addSlider(body_, title, 0, 100, 0, QStringLiteral("%"), false,
                                        [member](AdjustmentSettings& all) -> double& { return all.filter.volumetric.*member; });
        s->setToolTip(tip);
        return s;
    };
    using V = VolumetricLightSettings;
    slider(tr("Haze"), &V::haze, tr("How thick the air is: haze lit by the light, thinner in front of the subject"));
    slider(tr("Distance"), &V::distance,
           tr("How far into the scene the haze begins: low reaches up to the camera, high leaves all but the farthest parts clear"));
    AdjustmentSlider* contrast = slider(tr("Depth Contrast"), &V::depthContrast,
                                        tr("Spread out depths bunched together, such as a distant city, so the haze builds through them in steps; 0 keeps the depth as the model sees it"));
    slider(tr("Size"), &V::size, tr("How big the light is"));
    slider(tr("Intensity"), &V::intensity, tr("How bright the beams are"));
    slider(tr("Length"), &V::length, tr("How far from the light the beams reach"));
    slider(tr("Shafts"), &V::shafts, tr("How much the beams break up into separate shafts"));
    auto* clear = new QCheckBox(tr("Keep Subject Clear"), this);
    clear->setObjectName(QStringLiteral("KeepSubjectClear"));
    clear->setToolTip(tr("Keep the subject clear of the haze; off, it's hazed by its own distance, so a figure far off is misted"));
    body_->addWidget(clear);
    connect(clear, &QCheckBox::toggled, this, [this](bool on) { update([on](AdjustmentSettings& s) { s.filter.volumetric.keepsSubjectClear = on; }); });
    syncs_.append([this, clear, contrast](const AdjustmentSettings& s) {
        clear->setChecked(s.filter.volumetric.keepsSubjectClear);
        // Depth Contrast works on the depth, which only the depth model gives.
        const auto* edit = session_->adjustmentEdit();
        contrast->setVisible(edit && !edit->depth.isNull());
    });
}

// MARK: - Remove Background (FilterSheet.swift removeBackground)

void AdjustmentPanel::buildRemoveBackground() {
    body_->addWidget(caption(this, tr("Hide the background behind a layer mask, keeping the foreground subjects. The pixels stay, so the "
                                      "background can be painted back at any time.")));
    SegmentedControl* quality = nullptr;
    addSegments(tr("Quality"), {tr("Basic"), tr("Advanced")}, tr("Basic is quick; Advanced refines the mask against the layer's own detail, for hair and fur"),
                [](AdjustmentSettings& s, int index) { s.filter.background.quality = index == 1 ? BackgroundQuality::Advanced : BackgroundQuality::Basic; },
                &quality);
    quality->setObjectName(QStringLiteral("BackgroundQuality"));
    AdjustmentSlider* refine = addSlider(body_, tr("Refine"), 0, 40, 0, tr("px"), false,
                                         [](AdjustmentSettings& s) -> double& { return s.filter.background.refine; });
    refine->setToolTip(tr("Pull the mask onto the image's own edges, which recovers hair and fur"));
    AdjustmentSlider* contrast = addSlider(body_, tr("Contrast"), 0, 100, 0, QStringLiteral("%"), false,
                                           [](AdjustmentSettings& s) -> double& { return s.filter.background.contrast; });
    contrast->setToolTip(tr("Clear the haze that leaves background showing through thin areas"));
    AdjustmentSlider* shift = addSlider(body_, tr("Shift Edge"), -10, 10, 0, tr("px"), false,
                                        [](AdjustmentSettings& s) -> double& { return s.filter.background.shiftEdge; });
    shift->setToolTip(tr("Shrink the mask to drop the rim of background color around the subject, or grow it"));
    syncs_.append([this, quality, refine, contrast, shift](const AdjustmentSettings& s) {
        const bool advanced = s.filter.background.quality == BackgroundQuality::Advanced;
        quality->setCurrent(advanced ? 1 : 0);
        const bool changed = refine->isVisible() != advanced;
        for (AdjustmentSlider* slider : {refine, contrast, shift}) slider->setVisible(advanced);
        if (changed) adjustSize();
    });
}

// MARK: - Scanlines (FilterSheet.swift scanlinesControls)

void AdjustmentPanel::buildScanlines() {
    const struct {
        const char* title;
        double ScanlinesSettings::*member;
        double minimum, maximum;
        const char* unit;
        const char* tip;
    } controls[] = {
        {QT_TR_NOOP("Line Spacing"), &ScanlinesSettings::lineSpacing, 2, 32, "px", QT_TR_NOOP("How far apart the screen's lines are")},
        {QT_TR_NOOP("Thickness"), &ScanlinesSettings::thickness, 5, 100, "%", QT_TR_NOOP("How much of the gap a bright line fills; dimmer parts draw it thinner")},
        {QT_TR_NOOP("Glow"), &ScanlinesSettings::glow, 0, 100, "%", QT_TR_NOOP("Light blooming around the lines, like a CRT's phosphors")},
        {QT_TR_NOOP("Dots"), &ScanlinesSettings::dots, 0, 100, "%",
         QT_TR_NOOP("Break the lines into beads where the picture is darker than this, blending into solid lines where it's brighter")},
        {QT_TR_NOOP("Displace"), &ScanlinesSettings::displace, -100, 100, "px",
         QT_TR_NOOP("Lift the lines where the picture is bright, or lower them when negative, so they swell into its shapes")},
        {QT_TR_NOOP("Smoothness"), &ScanlinesSettings::smoothness, 0, 100, "%",
         QT_TR_NOOP("How far the brightness is smoothed before it displaces the lines, from sharp ridges to rounded hills")},
        {QT_TR_NOOP("Threshold"), &ScanlinesSettings::threshold, 0, 100, "%", QT_TR_NOOP("Draw no line where the picture is darker than this, leaving the screen dark")},
        {QT_TR_NOOP("Wobble"), &ScanlinesSettings::wobble, 0, 64, "px", QT_TR_NOOP("Make the lines waver sideways down the screen, like a CRT losing sync")},
        {QT_TR_NOOP("Color Split"), &ScanlinesSettings::split, 0, 16, "px", QT_TR_NOOP("Move the red and blue apart, for colored fringes on the lines")},
        {QT_TR_NOOP("Density"), &ScanlinesSettings::density, -100, 100, "", QT_TR_NOOP("Darker or lighter before the lines are drawn")},
        {QT_TR_NOOP("Contrast"), &ScanlinesSettings::contrast, -100, 100, "", nullptr},
        {QT_TR_NOOP("Black Level"), &ScanlinesSettings::blackLevel, 0, 100, "%",
         QT_TR_NOOP("How bright the lines are where the picture is black, so they show even over black")},
    };
    for (const auto& control : controls) {
        const auto member = control.member;
        const QString unit = QString::fromUtf8(control.unit);
        AdjustmentSlider* slider = addSlider(body_, tr(control.title), control.minimum, control.maximum, 0,
                                             unit == QStringLiteral("px") ? tr("px") : unit, false,
                                             [member](AdjustmentSettings& s) -> double& { return s.filter.scanlines.*member; });
        if (control.tip) slider->setToolTip(tr(control.tip));
    }
    QStringList colorChoices;
    for (int i = 0; i <= int(DitherColors::Original); ++i) colorChoices << ditherColorsName(DitherColors(i));
    QComboBox* colors = addChoice(tr("Colors"), colorChoices);
    colors->setObjectName(QStringLiteral("ScanlinesColors"));
    connect(colors, &QComboBox::activated, this,
            [this](int index) { update([index](AdjustmentSettings& s) { s.filter.scanlines.colors = DitherColors(index); }); });
    QWidget* pair = addColorPair();
    syncs_.append([this, colors, pair](const AdjustmentSettings& s) {
        colors->setCurrentIndex(int(s.filter.scanlines.colors));
        pair->setVisible(s.filter.scanlines.colors == DitherColors::TwoColors);
        adjustSize();
    });
}

// MARK: - Preview, the selection note, Cancel and OK

void AdjustmentPanel::addFooter() {
    if (!preview_) {
        preview_ = new QCheckBox(tr("Preview"), this);
        preview_->setObjectName(QStringLiteral("AdjustmentPreview"));
        body_->addWidget(preview_);
    }
    connect(preview_, &QCheckBox::toggled, this, [this](bool on) {
        if (!syncing_ && session_->adjustmentEdit()) session_->updateAdjustment(settings(), on);
    });
    const auto* edit = session_->adjustmentEdit();
    // Not for an adjustment layer: its eye in the layers panel shows the picture without it.
    if (edit && edit->layerEdit) preview_->hide();
    if (kind_ == AdjustmentKind::Levels) {
        body_->addWidget(caption(this, edit && edit->layerEdit ? tr("Underlying pixels · alpha-weighted histogram")
                                       : edit && edit->clip    ? tr("Original pixels · selection and alpha-weighted histogram")
                                                               : tr("Original pixels · alpha-weighted histogram")));
    } else if (edit && edit->clip) {
        selectionNote_ = caption(this, tr("Limited to the selection"));
        body_->addWidget(selectionNote_);
    }
    body_->addWidget(divider(this));
    auto* buttons = new QHBoxLayout;
    auto* cancel = new QPushButton(tr("Cancel"), this);
    cancel->setObjectName(QStringLiteral("AdjustmentCancel"));
    ok_ = new QPushButton(tr("OK"), this);
    ok_->setObjectName(QStringLiteral("PrimaryButton"));
    ok_->setDefault(true);
    buttons->addWidget(cancel);
    // Beside RGB Split: the layer's own channels, unshifted, as layers for Export As › Channel Pack. Not on an RGB Split
    // adjustment layer, which has no pixels of its own to split.
    if (kind_ == AdjustmentKind::RGBSplit && edit && !edit->layerEdit) {
        auto* split = new QPushButton(tr("Split to Layers"), this);
        split->setObjectName(QStringLiteral("SplitToLayers"));
        split->setToolTip(tr("Split the layer's original channels into four grayscale layers, Red, Green, Blue and Alpha, for "
                             "Export As › Channel Pack. Color under fully transparent pixels can't be recovered"));
        buttons->addWidget(split);
        connect(split, &QPushButton::clicked, this, [this] {
            EditorSession* session = session_;
            reject();
            session->splitChannels();
        });
    }
    buttons->addStretch(1);
    buttons->addWidget(ok_);
    body_->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &AdjustmentPanel::reject);
    connect(ok_, &QPushButton::clicked, this, &AdjustmentPanel::accept);
}

} // namespace pe
