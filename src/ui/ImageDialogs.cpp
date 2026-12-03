#include "ui/ImageDialogs.h"

#include "document/EditorSession.h"
#include "theme/Theme.h"

#include <QButtonGroup>
#include <QColorDialog>
#include <QSlider>
#include <QStyle>
#include <QFrame>
#include <QIntValidator>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDoubleValidator>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPushButton>
#include <QRadioButton>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>
#include <functional>

namespace pe {

namespace {

int token(const char* key) { return int(Theme::size(QString::fromLatin1(key))); }

enum class Unit { Pixels, Percent, Inches, Centimeters };
const QStringList unitNames = {QStringLiteral("Pixels"), QStringLiteral("Percent"), QStringLiteral("Inches"), QStringLiteral("Centimeters")};

double toDisplay(double pixels, int original, Unit unit, double resolution) {
    switch (unit) {
    case Unit::Pixels: return pixels;
    case Unit::Percent: return pixels / original * 100;
    case Unit::Inches: return pixels / resolution;
    case Unit::Centimeters: return pixels / resolution * 2.54;
    }
    return pixels;
}

double toPixels(double value, int original, Unit unit, double resolution) {
    switch (unit) {
    case Unit::Pixels: return value;
    case Unit::Percent: return value / 100 * original;
    case Unit::Inches: return value * resolution;
    case Unit::Centimeters: return value / 2.54 * resolution;
    }
    return value;
}

QString number(double value) {
    return QLocale::c().toString(std::round(value * 1000) / 1000, 'g', 10);
}

QString memory(qint64 width, qint64 height) {
    return QLocale::system().formattedDataSize(width * height * 4, 1, QLocale::DataSizeTraditionalFormat);
}

// A dialog's frame: padding, a bold title, and Cancel / OK at the bottom.
struct Frame {
    QDialog* dialog;
    QVBoxLayout* body;
    QPushButton* ok;
};

Frame makeFrame(QWidget* parent, const QString& title, const QString& okTitle) {
    auto* dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(title);
    auto* layout = new QVBoxLayout(dialog);
    const int padding = token("size.selectionAmount.padding");
    layout->setContentsMargins(padding, padding, padding, padding);
    layout->setSpacing(token("size.selectionAmount.spacing"));
    auto* heading = new QLabel(title, dialog);
    heading->setObjectName(QStringLiteral("DialogTitle"));
    layout->addWidget(heading);
    auto* body = new QVBoxLayout;
    body->setSpacing(token("size.selectionAmount.spacing") / 2);
    layout->addLayout(body);
    auto* buttons = new QHBoxLayout;
    auto* cancel = new QPushButton(QObject::tr("Cancel"), dialog);
    auto* ok = new QPushButton(okTitle, dialog);
    ok->setObjectName(QStringLiteral("PrimaryButton"));
    ok->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addStretch(1);
    buttons->addWidget(ok);
    layout->addLayout(buttons);
    QObject::connect(cancel, &QPushButton::clicked, dialog, &QDialog::reject);
    return {dialog, body, ok};
}

QLabel* note(QWidget* parent, const QString& text = {}) {
    auto* label = new QLabel(text, parent);
    label->setObjectName(QStringLiteral("ToolHeaderNote"));
    label->setWordWrap(true);
    return label;
}

QLineEdit* numberField(QWidget* parent) {
    auto* field = new QLineEdit(parent);
    auto* validator = new QDoubleValidator(field);
    validator->setLocale(QLocale::c());
    field->setValidator(validator);
    field->setAlignment(Qt::AlignRight);
    return field;
}

} // namespace

void showCanvasSizeDialog(QWidget* parent, EditorSession* session) {
    if (!session || !session->document() || !session->canEditLayers()) return;
    const Document& doc = *session->document();
    const int originalWidth = doc.width, originalHeight = doc.height;
    const double resolution = doc.resolution;
    Frame frame = makeFrame(parent, QObject::tr("Canvas Size"), QObject::tr("OK"));
    QDialog* dialog = frame.dialog;
    dialog->setFixedWidth(token("size.canvasSizeDialog.width"));
    frame.body->addWidget(new QLabel(QObject::tr("Current: %1 × %2 pixels").arg(originalWidth).arg(originalHeight), dialog));
    frame.body->addWidget(note(dialog, QObject::tr("%1 uncompressed RGBA canvas").arg(memory(originalWidth, originalHeight))));

    struct State {
        double width, height;
        bool relative = false, locked = false;
        Unit unit = Unit::Pixels;
        int anchor = 4;
    };
    auto state = std::make_shared<State>(State{double(originalWidth), double(originalHeight)});

    auto* grid = new QGridLayout;
    auto* units = new QComboBox(dialog);
    units->addItems(unitNames);
    grid->addWidget(new QLabel(QObject::tr("Units"), dialog), 0, 0);
    grid->addWidget(units, 0, 1);
    auto* width = numberField(dialog);
    auto* height = numberField(dialog);
    width->setObjectName(QStringLiteral("CanvasWidthField"));
    height->setObjectName(QStringLiteral("CanvasHeightField"));
    grid->addWidget(new QLabel(QObject::tr("Width"), dialog), 1, 0);
    grid->addWidget(width, 1, 1);
    grid->addWidget(new QLabel(QObject::tr("Height"), dialog), 2, 0);
    grid->addWidget(height, 2, 1);
    frame.body->addLayout(grid);
    auto* relative = new QCheckBox(QObject::tr("Relative to current dimensions"), dialog);
    auto* locked = new QCheckBox(QObject::tr("Lock original aspect ratio"), dialog);
    frame.body->addWidget(relative);
    frame.body->addWidget(locked);
    QLabel* result = note(dialog);
    frame.body->addWidget(result);

    // The anchor: nine dots, the chosen one filled.
    auto* anchorRow = new QHBoxLayout;
    auto* anchors = new QGridLayout;
    anchors->setSpacing(3);
    auto* group = new QButtonGroup(dialog);
    const QStringList anchorNames = {QObject::tr("Top left"),    QObject::tr("Top center"),    QObject::tr("Top right"),
                                     QObject::tr("Middle left"), QObject::tr("Center"),        QObject::tr("Middle right"),
                                     QObject::tr("Bottom left"), QObject::tr("Bottom center"), QObject::tr("Bottom right")};
    for (int i = 0; i < 9; ++i) {
        auto* dot = new QRadioButton(dialog);
        dot->setToolTip(anchorNames[i]);
        dot->setAccessibleName(anchorNames[i]);
        dot->setChecked(i == 4);
        group->addButton(dot, i);
        anchors->addWidget(dot, i / 3, i % 3);
    }
    auto* anchorColumn = new QVBoxLayout;
    anchorColumn->addWidget(new QLabel(QObject::tr("Anchor"), dialog));
    anchorColumn->addLayout(anchors);
    anchorRow->addLayout(anchorColumn);
    auto* anchorText = new QVBoxLayout;
    auto* anchorName = new QLabel(anchorNames[4], dialog);
    anchorName->setObjectName(QStringLiteral("FieldTitle"));
    anchorText->addWidget(anchorName);
    anchorText->addWidget(note(dialog, QObject::tr("Keeps this point fixed. Artwork is not scaled; cropped content remains outside the canvas.")));
    anchorText->addStretch(1);
    anchorRow->addLayout(anchorText, 1);
    frame.body->addLayout(anchorRow);

    auto* extension = new QComboBox(dialog);
    extension->addItems({QObject::tr("Transparent"), QObject::tr("Foreground"), QObject::tr("Background"), QObject::tr("Black"),
                         QObject::tr("White")});
    auto* extensionRow = new QHBoxLayout;
    extensionRow->addWidget(new QLabel(QObject::tr("Canvas extension"), dialog));
    extensionRow->addWidget(extension, 1);
    frame.body->addLayout(extensionRow);

    const auto valid = [state] {
        const double w = std::round(state->width), h = std::round(state->height);
        return std::isfinite(w) && std::isfinite(h) && w >= 1 && h >= 1 && w <= DocumentLimits::maxSide && h <= DocumentLimits::maxSide;
    };
    const auto show = [=] {
        const QSignalBlocker a(width), b(height);
        width->setText(number(toDisplay(state->width - (state->relative ? originalWidth : 0), originalWidth, state->unit, resolution)));
        height->setText(number(toDisplay(state->height - (state->relative ? originalHeight : 0), originalHeight, state->unit, resolution)));
    };
    const auto summarize = [=] {
        if (valid()) {
            const int w = int(std::lround(state->width)), h = int(std::lround(state->height));
            result->setText(QObject::tr("New: %1 × %2 pixels · %3 uncompressed").arg(w).arg(h).arg(memory(w, h)));
            result->setObjectName(QStringLiteral("ToolHeaderNote"));
        } else {
            result->setText(QObject::tr("Final dimensions must be 1–%1 pixels per side.").arg(QLocale::system().toString(DocumentLimits::maxSide)));
            result->setObjectName(QStringLiteral("Warning"));
        }
        result->style()->unpolish(result);
        result->style()->polish(result);
        frame.ok->setEnabled(valid());
    };
    const auto typed = [=](bool widthAxis, const QString& text) {
        bool ok = false;
        const double value = QLocale::c().toDouble(text, &ok);
        if (!ok) return;
        const int original = widthAxis ? originalWidth : originalHeight;
        const double pixels = toPixels(value, original, state->unit, resolution) + (state->relative ? original : 0);
        if (widthAxis) {
            state->width = pixels;
            if (state->locked) state->height = pixels * originalHeight / originalWidth;
        } else {
            state->height = pixels;
            if (state->locked) state->width = pixels * originalWidth / originalHeight;
        }
        const QSignalBlocker block(widthAxis ? height : width);
        QLineEdit* other = widthAxis ? height : width;
        const int otherOriginal = widthAxis ? originalHeight : originalWidth;
        other->setText(number(toDisplay((widthAxis ? state->height : state->width) - (state->relative ? otherOriginal : 0), otherOriginal,
                                        state->unit, resolution)));
        summarize();
    };
    QObject::connect(width, &QLineEdit::textEdited, dialog, [=](const QString& text) { typed(true, text); });
    QObject::connect(height, &QLineEdit::textEdited, dialog, [=](const QString& text) { typed(false, text); });
    QObject::connect(units, &QComboBox::currentIndexChanged, dialog, [=](int index) {
        state->unit = Unit(index);
        show();
    });
    QObject::connect(relative, &QCheckBox::toggled, dialog, [=](bool on) {
        state->relative = on;
        show();
    });
    QObject::connect(locked, &QCheckBox::toggled, dialog, [=](bool on) {
        state->locked = on;
        if (on) {
            state->height = state->width * originalHeight / originalWidth;
            show();
            summarize();
        }
    });
    QObject::connect(group, &QButtonGroup::idClicked, dialog, [=](int id) {
        state->anchor = id;
        anchorName->setText(anchorNames[id]);
    });
    QObject::connect(frame.ok, &QPushButton::clicked, dialog, [=] {
        if (!valid()) return;
        std::optional<QColor> fill;
        switch (extension->currentIndex()) {
        case 1: fill = session->foregroundColor(); break;
        case 2: fill = session->backgroundColor(); break;
        case 3: fill = QColor(Qt::black); break;
        case 4: fill = QColor(Qt::white); break;
        default: break;
        }
        session->resizeCanvas(int(std::lround(state->width)), int(std::lround(state->height)), state->anchor, fill);
        dialog->accept();
    });
    show();
    summarize();
    dialog->open();
    width->setFocus();
    width->selectAll();
}

void showImageSizeDialog(QWidget* parent, EditorSession* session) {
    if (!session || !session->document() || !session->canEditLayers()) return;
    const Document& doc = *session->document();
    const int originalWidth = doc.width, originalHeight = doc.height;
    Frame frame = makeFrame(parent, QObject::tr("Image Size"), QObject::tr("Resize"));
    QDialog* dialog = frame.dialog;
    dialog->setFixedWidth(token("size.imageSizeDialog.width"));
    frame.body->addWidget(note(dialog, QObject::tr("Current: %1 × %2 pixels").arg(originalWidth).arg(originalHeight)));

    struct State {
        double width, height, resolution;
        bool locked = true, resample = true;
        Unit unit = Unit::Pixels;
    };
    auto state = std::make_shared<State>(State{double(originalWidth), double(originalHeight), doc.resolution});

    auto* grid = new QGridLayout;
    auto* units = new QComboBox(dialog);
    units->addItems(unitNames);
    grid->addWidget(new QLabel(QObject::tr("Units"), dialog), 0, 0);
    grid->addWidget(units, 0, 1, 1, 2);
    auto* width = numberField(dialog);
    auto* height = numberField(dialog);
    auto* resolution = numberField(dialog);
    width->setObjectName(QStringLiteral("ImageWidthField"));
    grid->addWidget(new QLabel(QObject::tr("Width"), dialog), 1, 0);
    grid->addWidget(width, 1, 1, 1, 2);
    grid->addWidget(new QLabel(QObject::tr("Height"), dialog), 2, 0);
    grid->addWidget(height, 2, 1, 1, 2);
    grid->addWidget(new QLabel(QObject::tr("Resolution"), dialog), 3, 0);
    grid->addWidget(resolution, 3, 1);
    grid->addWidget(note(dialog, QObject::tr("pixels/inch")), 3, 2);
    frame.body->addLayout(grid);
    auto* locked = new QCheckBox(QObject::tr("Lock aspect ratio"), dialog);
    locked->setChecked(true);
    auto* resample = new QCheckBox(QObject::tr("Resample"), dialog);
    resample->setChecked(true);
    frame.body->addWidget(locked);
    frame.body->addWidget(resample);
    auto* sampling = new QComboBox(dialog);
    sampling->addItems({QObject::tr("Nearest Neighbor"), QObject::tr("Smooth"), QObject::tr("High Quality")});
    sampling->setCurrentIndex(2);
    auto* samplingRow = new QHBoxLayout;
    samplingRow->addWidget(new QLabel(QObject::tr("Sampling"), dialog));
    samplingRow->addWidget(sampling, 1);
    frame.body->addLayout(samplingRow);
    QLabel* explanation = note(dialog);
    QLabel* result = note(dialog);
    frame.body->addWidget(explanation);
    frame.body->addWidget(result);

    const auto valid = [state] {
        const double w = std::round(state->width), h = std::round(state->height);
        return std::isfinite(w) && std::isfinite(h) && std::isfinite(state->resolution) && state->resolution >= 1 &&
               state->resolution <= 9600 && w >= 1 && h >= 1 && w <= DocumentLimits::maxSide && h <= DocumentLimits::maxSide;
    };
    const auto show = [=] {
        const QSignalBlocker a(width), b(height), c(resolution);
        width->setText(number(toDisplay(state->width, originalWidth, state->unit, state->resolution)));
        height->setText(number(toDisplay(state->height, originalHeight, state->unit, state->resolution)));
        resolution->setText(number(state->resolution));
        explanation->setText(state->resample ? QObject::tr("Resizes layer pixels and applies existing transforms. Undo restores the originals.")
                                             : QObject::tr("Only print dimensions and resolution change. Pixels stay unchanged."));
        sampling->setEnabled(state->resample);
        locked->setEnabled(state->resample);
        result->setText(valid() ? QObject::tr("Result: %1 × %2 pixels").arg(qRound(state->width)).arg(qRound(state->height))
                                : QObject::tr("Use 1–%1 pixels per side and 1–9,600 pixels/inch.").arg(QLocale::system().toString(DocumentLimits::maxSide)));
        frame.ok->setEnabled(valid());
    };
    const auto typed = [=](bool widthAxis, const QString& text) {
        bool ok = false;
        const double value = QLocale::c().toDouble(text, &ok);
        if (!ok || value <= 0) return;
        if (!state->resample) {
            // Pixels stay: the print size sets the resolution.
            const double pixels = widthAxis ? state->width : state->height;
            if (state->unit == Unit::Inches) state->resolution = pixels / value;
            if (state->unit == Unit::Centimeters) state->resolution = pixels / value * 2.54;
        } else {
            const double pixels = toPixels(value, widthAxis ? originalWidth : originalHeight, state->unit, state->resolution);
            if (widthAxis) {
                if (state->locked) state->height = pixels * state->height / state->width;
                state->width = pixels;
            } else {
                if (state->locked) state->width = pixels * state->width / state->height;
                state->height = pixels;
            }
        }
        const QSignalBlocker block(widthAxis ? width : height);
        show();
    };
    QObject::connect(width, &QLineEdit::textEdited, dialog, [=](const QString& text) { typed(true, text); });
    QObject::connect(height, &QLineEdit::textEdited, dialog, [=](const QString& text) { typed(false, text); });
    QObject::connect(resolution, &QLineEdit::textEdited, dialog, [=](const QString& text) {
        bool ok = false;
        const double value = QLocale::c().toDouble(text, &ok);
        if (!ok || value <= 0) return;
        // With print units, resampling keeps the print size and changes the pixels.
        if (state->resample && (state->unit == Unit::Inches || state->unit == Unit::Centimeters)) {
            state->width *= value / state->resolution;
            state->height *= value / state->resolution;
        }
        state->resolution = value;
        const QSignalBlocker block(resolution);
        show();
    });
    QObject::connect(units, &QComboBox::currentIndexChanged, dialog, [=](int index) {
        state->unit = Unit(index);
        show();
    });
    QObject::connect(locked, &QCheckBox::toggled, dialog, [=](bool on) { state->locked = on; });
    QObject::connect(resample, &QCheckBox::toggled, dialog, [=](bool on) {
        state->resample = on;
        if (!on) {
            state->width = originalWidth;
            state->height = originalHeight;
            state->locked = true;
            locked->setChecked(true);
            if (state->unit == Unit::Pixels || state->unit == Unit::Percent) units->setCurrentIndex(int(Unit::Inches));
        }
        show();
    });
    QObject::connect(frame.ok, &QPushButton::clicked, dialog, [=] {
        if (!valid()) return;
        const Sampling choice = sampling->currentIndex() == 0 ? Sampling::Nearest : sampling->currentIndex() == 1 ? Sampling::Smooth : Sampling::High;
        session->resizeImage(int(std::lround(state->width)), int(std::lround(state->height)), state->resolution, choice);
        dialog->accept();
    });
    show();
    dialog->open();
    width->setFocus();
    width->selectAll();
}

void showTrimDialog(QWidget* parent, EditorSession* session) {
    if (!session || !session->document() || !session->canEditLayers()) return;
    Frame frame = makeFrame(parent, QObject::tr("Trim"), QObject::tr("OK"));
    QDialog* dialog = frame.dialog;
    auto* basedOn = new QLabel(QObject::tr("Based On"), dialog);
    basedOn->setObjectName(QStringLiteral("FieldTitle"));
    frame.body->addWidget(basedOn);
    auto* group = new QButtonGroup(dialog);
    const QStringList bases = {QObject::tr("Transparent Pixels"), QObject::tr("Top Left Pixel Color"), QObject::tr("Bottom Right Pixel Color")};
    for (int i = 0; i < bases.size(); ++i) {
        auto* option = new QRadioButton(bases[i], dialog);
        option->setChecked(i == 0);
        group->addButton(option, i);
        frame.body->addWidget(option);
    }
    auto* away = new QLabel(QObject::tr("Trim Away"), dialog);
    away->setObjectName(QStringLiteral("FieldTitle"));
    frame.body->addWidget(away);
    auto* sides = new QGridLayout;
    auto* top = new QCheckBox(QObject::tr("Top"), dialog);
    auto* bottom = new QCheckBox(QObject::tr("Bottom"), dialog);
    auto* left = new QCheckBox(QObject::tr("Left"), dialog);
    auto* right = new QCheckBox(QObject::tr("Right"), dialog);
    for (QCheckBox* box : {top, bottom, left, right}) box->setChecked(true);
    sides->addWidget(top, 0, 0);
    sides->addWidget(bottom, 0, 1);
    sides->addWidget(left, 1, 0);
    sides->addWidget(right, 1, 1);
    frame.body->addLayout(sides);
    QObject::connect(frame.ok, &QPushButton::clicked, dialog, [=] {
        EditorSession::TrimOptions options;
        options.basis = EditorSession::TrimBasis(group->checkedId());
        options.top = top->isChecked();
        options.bottom = bottom->isChecked();
        options.left = left->isChecked();
        options.right = right->isChecked();
        session->trim(options);
        dialog->accept();
    });
    dialog->open();
}

void showGridSettingsDialog(QWidget* parent, EditorSession* session, std::function<void()> saved) {
    if (!session || !session->document()) return;
    struct State {
        int spacing;
        int subdivisions;
        GridAppearance appearance;
    };
    auto state = std::make_shared<State>(State{session->layoutGrid().spacing(), session->layoutGrid().subdivisions(), session->gridAppearance()});
    Frame frame = makeFrame(parent, QObject::tr("Grid Settings"), QObject::tr("OK"));
    QDialog* dialog = frame.dialog;
    dialog->setObjectName(QStringLiteral("GridSettingsDialog"));
    dialog->setFixedWidth(token("size.gridSettings.width"));
    const int labelWidth = token("size.gridSettings.labelWidth");
    const auto row = [&](const QString& title) {
        auto* layout = new QHBoxLayout;
        auto* label = new QLabel(title, dialog);
        label->setFixedWidth(labelWidth);
        layout->addWidget(label);
        frame.body->addLayout(layout);
        return layout;
    };
    auto* color = new QComboBox(dialog);
    color->setObjectName(QStringLiteral("GridColor"));
    color->addItems(GridAppearance::presetNames());
    auto* swatch = new QToolButton(dialog);
    swatch->setObjectName(QStringLiteral("GridSwatch"));
    swatch->setToolTip(QObject::tr("Choose a custom grid color"));
    auto* colorRow = row(QObject::tr("Color"));
    colorRow->addWidget(color, 1);
    colorRow->addWidget(swatch);
    auto* style = new QComboBox(dialog);
    style->setObjectName(QStringLiteral("GridStyle"));
    style->addItems(GridAppearance::styleNames());
    row(QObject::tr("Style"))->addWidget(style, 1);
    auto* opacitySlider = new QSlider(Qt::Horizontal, dialog);
    opacitySlider->setRange(GridAppearance::minOpacity, GridAppearance::maxOpacity);
    auto* opacityField = new QLineEdit(dialog);
    opacityField->setObjectName(QStringLiteral("GridOpacityField"));
    opacityField->setValidator(new QIntValidator(GridAppearance::minOpacity, GridAppearance::maxOpacity, opacityField));
    opacityField->setAlignment(Qt::AlignRight);
    opacityField->setFixedWidth(48);
    auto* opacityRow = row(QObject::tr("Opacity"));
    opacityRow->addWidget(opacitySlider, 1);
    opacityRow->addWidget(opacityField);
    opacityRow->addWidget(new QLabel(QStringLiteral("%"), dialog));
    auto* line = new QFrame(dialog);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(1);
    frame.body->addWidget(line);
    auto* spacing = new QLineEdit(dialog);
    spacing->setObjectName(QStringLiteral("GridSpacingField"));
    spacing->setValidator(new QIntValidator(0, 99999, spacing));
    auto* spacingRow = row(QObject::tr("Gridline every"));
    spacingRow->addWidget(spacing, 1);
    spacingRow->addWidget(note(dialog, QObject::tr("pixels")));
    auto* subdivisions = new QLineEdit(dialog);
    subdivisions->setObjectName(QStringLiteral("GridSubdivisionsField"));
    subdivisions->setValidator(new QIntValidator(0, 999, subdivisions));
    row(QObject::tr("Subdivisions"))->addWidget(subdivisions, 1);
    QLabel* summary = note(dialog);
    frame.body->addWidget(summary);
    auto* restore = new QPushButton(QObject::tr("Restore Defaults"), dialog);
    // Between Cancel and the stretch, as in the original.
    if (auto* buttons = qobject_cast<QHBoxLayout*>(static_cast<QVBoxLayout*>(dialog->layout())->itemAt(dialog->layout()->count() - 1)->layout()))
        buttons->insertWidget(1, restore);

    const auto valid = [state] {
        return state->spacing >= LayoutGrid::minSpacing && state->spacing <= LayoutGrid::maxSpacing &&
               state->subdivisions >= LayoutGrid::minSubdivisions && state->subdivisions <= LayoutGrid::maxSubdivisions &&
               state->subdivisions <= state->spacing;
    };
    auto syncing = std::make_shared<bool>(false);
    const auto sync = [=] {
        *syncing = true;
        color->setCurrentIndex(int(state->appearance.preset));
        style->setCurrentIndex(int(state->appearance.style));
        opacitySlider->setValue(state->appearance.opacity);
        if (opacityField->text().toInt() != state->appearance.opacity) opacityField->setText(QString::number(state->appearance.opacity));
        if (spacing->text().toInt() != state->spacing || spacing->text().isEmpty()) spacing->setText(QString::number(state->spacing));
        if (subdivisions->text().toInt() != state->subdivisions || subdivisions->text().isEmpty())
            subdivisions->setText(QString::number(state->subdivisions));
        swatch->setStyleSheet(QStringLiteral("QToolButton#GridSwatch { background: %1; }").arg(state->appearance.color().name()));
        const bool ok = valid();
        const LayoutGrid grid(state->spacing, state->subdivisions);
        summary->setObjectName(ok ? QStringLiteral("ToolHeaderNote") : QStringLiteral("Warning"));
        summary->style()->unpolish(summary);
        summary->style()->polish(summary);
        summary->setText(ok ? QObject::tr("A subdivision every %1 pixels.").arg(QLocale::system().toString(std::round(grid.step() * 100) / 100, 'g', 6))
                            : QObject::tr("Use gridlines every %1–%2 pixels and %3–%4 subdivisions, no more than the pixels between gridlines.")
                                  .arg(LayoutGrid::minSpacing).arg(QLocale::system().toString(LayoutGrid::maxSpacing))
                                  .arg(LayoutGrid::minSubdivisions).arg(LayoutGrid::maxSubdivisions));
        frame.ok->setEnabled(ok);
        if (ok) session->previewGrid(std::pair{grid, state->appearance});
        *syncing = false;
    };
    sync();
    QObject::connect(color, &QComboBox::currentIndexChanged, dialog, [=](int index) {
        if (*syncing) return;
        state->appearance.preset = GridAppearance::Preset(index);
        sync();
    });
    QObject::connect(swatch, &QToolButton::clicked, dialog, [=] {
        const QColor picked = QColorDialog::getColor(state->appearance.color(), dialog, QObject::tr("Grid Color"));
        if (!picked.isValid() || picked == state->appearance.color()) return;
        state->appearance.customColor = picked;
        state->appearance.preset = GridAppearance::Preset::Custom;
        sync();
    });
    QObject::connect(style, &QComboBox::currentIndexChanged, dialog, [=](int index) {
        if (*syncing) return;
        state->appearance.style = GridAppearance::Style(index);
        sync();
    });
    QObject::connect(opacitySlider, &QSlider::valueChanged, dialog, [=](int value) {
        if (*syncing) return;
        state->appearance.opacity = value;
        sync();
    });
    QObject::connect(opacityField, &QLineEdit::textEdited, dialog, [=](const QString& text) {
        if (text.isEmpty()) return;
        state->appearance.opacity = std::clamp(text.toInt(), GridAppearance::minOpacity, GridAppearance::maxOpacity);
        sync();
    });
    QObject::connect(spacing, &QLineEdit::textEdited, dialog, [=](const QString& text) {
        state->spacing = text.toInt();
        sync();
    });
    QObject::connect(subdivisions, &QLineEdit::textEdited, dialog, [=](const QString& text) {
        state->subdivisions = text.toInt();
        sync();
    });
    QObject::connect(restore, &QPushButton::clicked, dialog, [=] {
        // The Custom color is kept, so it's still there if Custom is chosen again.
        const LayoutGrid defaults;
        const GridAppearance appearance;
        state->spacing = defaults.spacing();
        state->subdivisions = defaults.subdivisions();
        state->appearance.preset = appearance.preset;
        state->appearance.style = appearance.style;
        state->appearance.opacity = appearance.opacity;
        sync();
    });
    QObject::connect(frame.ok, &QPushButton::clicked, dialog, [=] {
        if (!valid()) return;
        session->previewGrid(std::nullopt);
        session->setLayoutGrid(LayoutGrid(state->spacing, state->subdivisions), state->appearance);
        if (saved) saved();
        dialog->accept();
    });
    QObject::connect(dialog, &QDialog::rejected, dialog, [session] { session->previewGrid(std::nullopt); });
    dialog->open();
}

} // namespace pe
