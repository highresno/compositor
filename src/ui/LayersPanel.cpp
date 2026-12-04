#include "ui/LayersPanel.h"

#include "document/BlendMode.h"
#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"
#include "ui/LayerList.h"

#include <QAction>
#include <QActionGroup>
#include <QEnterEvent>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <cmath>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }

QFrame* divider(QWidget* parent) {
    auto* line = new QFrame(parent);
    line->setObjectName(QStringLiteral("Divider"));
    line->setFixedHeight(token("size.divider"));
    return line;
}

// A pop-up button with a chevron at its right end, like the original's capsule pop-ups.
class PopupButton : public QPushButton {
public:
    using QPushButton::QPushButton;

protected:
    void paintEvent(QPaintEvent* event) override {
        QPushButton::paintEvent(event);
        QPainter painter(this);
        const int side = 12;
        const QRect area(width() - side - 10, (height() - side) / 2, side, side);
        Icons::get(Icon::ChevronDown).paint(&painter, area, Qt::AlignCenter, isEnabled() ? QIcon::Normal : QIcon::Disabled);
    }
};

// The search field: Escape leaves it.
class SearchField : public QLineEdit {
public:
    using QLineEdit::QLineEdit;
    std::function<void()> end;

protected:
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape && end) {
            end();
            return;
        }
        QLineEdit::keyPressEvent(event);
    }
};

} // namespace

// MARK: - Panel

LayersPanel::LayersPanel(EditorSession* session, QWidget* parent) : QWidget(parent), session_(session) {
    setObjectName(QStringLiteral("LayersPanel"));
    setAttribute(Qt::WA_StyledBackground);
    setMinimumWidth(token("size.layersPanel.minWidth"));
    setMaximumWidth(token("size.layersPanel.maxWidth"));

    model_ = new LayerListModel(session_, this);
    list_ = new LayerListView(session_, model_, this);
    connect(list_, &LayerListView::editAdjustmentRequested, this, &LayersPanel::editAdjustmentRequested);
    connect(list_, &LayerListView::editTextRequested, this, &LayersPanel::editTextRequested);
    connect(list_, &LayerListView::editSmartObjectRequested, this, &LayersPanel::editSmartObjectRequested);
    connect(list_, &LayerListView::layersDroppedOutside, this, &LayersPanel::layersDroppedOutside);
    connect(list_, &LayerListView::exportLayersRequested, this, &LayersPanel::exportLayersRequested);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(buildHeader());
    layout->addWidget(divider(this));
    layout->addWidget(buildAppearance());
    layout->addWidget(divider(this));
    body_ = new QStackedWidget(this);
    body_->addWidget(list_);
    body_->addWidget(buildEmptyState());
    layout->addWidget(body_, 1);
    layout->addWidget(divider(this));
    layout->addWidget(buildFooter());

    connect(session_, &EditorSession::documentChanged, this, &LayersPanel::refresh);
    connect(session_, &EditorSession::activeLayerChanged, this, &LayersPanel::refresh);
    connect(session_, &EditorSession::effectsChanged, this, &LayersPanel::refresh);
    connect(model_, &QAbstractItemModel::modelReset, this, &LayersPanel::refresh);
    refresh();
}

QWidget* LayersPanel::buildHeader() {
    auto* header = new QWidget(this);
    header->setObjectName(QStringLiteral("LayersHeader"));
    auto* row = new QHBoxLayout(header);
    row->setContentsMargins(token("size.layersPanel.headerPaddingLeft"), token("size.layersPanel.headerPaddingY"),
                            token("size.layersPanel.headerPaddingRight"), token("size.layersPanel.headerPaddingY"));
    row->setSpacing(2);
    title_ = new QLabel(tr("Layers"), header);
    title_->setObjectName(QStringLiteral("LayersPanelHeader"));
    title_->setFont(Theme::font(FontRole::ControlStrong));
    title_->setFixedHeight(token("size.layersPanel.headerHeight"));
    auto* search = new SearchField(header);
    search_ = search;
    search_->setObjectName(QStringLiteral("LayerSearchField"));
    search_->setPlaceholderText(tr("Search layers"));
    search_->setFixedHeight(token("size.layersPanel.headerHeight"));
    search_->addAction(Icons::get(Icon::Search), QLineEdit::LeadingPosition);
    search_->hide();
    search->end = [this] { setSearching(false); };
    connect(search_, &QLineEdit::textChanged, model_, &LayerListModel::setSearchText);
    connect(search_, &QLineEdit::editingFinished, this, [this] {
        if (search_->text().isEmpty() && !search_->hasFocus()) setSearching(false);
    });

    const int icon = token("size.layersPanel.headerIcon");
    searchButton_ = new QToolButton(header);
    searchButton_->setObjectName(QStringLiteral("LayersHeaderButton"));
    searchButton_->setFixedSize(icon, icon);
    searchButton_->setIcon(Icons::get(Icon::Search));
    searchButton_->setToolTip(tr("Search layers by name"));
    connect(searchButton_, &QToolButton::clicked, this, [this] { setSearching(search_->isHidden()); });
    filterButton_ = new QToolButton(header);
    filterButton_->setObjectName(QStringLiteral("LayersHeaderButton"));
    filterButton_->setFixedSize(icon, icon);
    filterButton_->setIcon(Icons::get(Icon::FilterList));
    filterButton_->setToolTip(tr("Show only some kinds of layer"));
    connect(filterButton_, &QToolButton::clicked, this, &LayersPanel::showKindFilter);
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        searchButton_->setIcon(Icons::get(search_->isHidden() ? Icon::Search : Icon::Close));
        filterButton_->setIcon(Icons::get(Icon::FilterList));
    });

    row->addWidget(title_);
    row->addWidget(search_, 1);
    row->addStretch(0);
    row->addWidget(searchButton_);
    row->addWidget(filterButton_);
    return header;
}

void LayersPanel::setSearching(bool searching) {
    if (!searching) {
        search_->clear();
        search_->hide();
        title_->show();
        searchButton_->setIcon(Icons::get(Icon::Search));
        searchButton_->setToolTip(tr("Search layers by name"));
        list_->setFocus();
        return;
    }
    title_->hide();
    search_->show();
    search_->setFocus();
    searchButton_->setIcon(Icons::get(Icon::Close));
    searchButton_->setToolTip(tr("Close the search"));
}

void LayersPanel::showKindFilter() {
    QMenu menu(this);
    const QSet<LayerKind> current = model_->kindFilter();
    QAction* all = menu.addAction(Icons::get(Icon::Layers), tr("All Layers"));
    all->setCheckable(true);
    all->setChecked(current.isEmpty());
    menu.addSeparator();
    const struct { LayerKind kind; Icon icon; const char* title; } kinds[] = {
        {LayerKind::Image, Icon::Image, "Images"},         {LayerKind::Shape, Icon::ToolShape, "Shapes"},
        {LayerKind::Text, Icon::ToolType, "Text"},         {LayerKind::Folder, Icon::Folder, "Folders"},
        {LayerKind::Adjustment, Icon::LayerAdjustment, "Adjustments"},
    };
    QHash<QAction*, LayerKind> actions;
    for (const auto& entry : kinds) {
        QAction* action = menu.addAction(Icons::get(entry.icon), tr(entry.title));
        action->setCheckable(true);
        action->setChecked(current.contains(entry.kind));
        actions.insert(action, entry.kind);
    }
    menu.addSeparator();
    QAction* selected = menu.addAction(Icons::get(Icon::Visible), tr("Selected"));
    selected->setCheckable(true);
    selected->setChecked(current.contains(LayerKind::Selected));
    actions.insert(selected, LayerKind::Selected);
    QAction* chosen = menu.exec(filterButton_->mapToGlobal(QPoint(0, filterButton_->height())));
    if (!chosen) return;
    QSet<LayerKind> next = current;
    if (chosen == all) next.clear();
    else if (chosen->isChecked()) next.insert(actions.value(chosen));
    else next.remove(actions.value(chosen));
    model_->setKindFilter(next);
}

QWidget* LayersPanel::buildAppearance() {
    auto* box = new QWidget(this);
    auto* column = new QVBoxLayout(box);
    const int padding = token("size.layersPanel.controlsPadding");
    column->setContentsMargins(padding, padding, padding, padding);
    column->setSpacing(token("size.layersPanel.controlsSpacing"));

    blendRow_ = new QWidget(box);
    auto* blendRow = new QHBoxLayout(blendRow_);
    blendRow->setContentsMargins(0, 0, 0, 0);
    auto* blendLabel = new QLabel(tr("Blend"), blendRow_);
    blendLabel->setObjectName(QStringLiteral("CaptionLabel"));
    blend_ = new PopupButton(blendRow_);
    blend_->setObjectName(QStringLiteral("BlendModeButton"));
    blend_->setToolTip(tr("Blend mode"));
    blend_->setMinimumWidth(60);
    // Grouped as Photoshop groups them, with a line between; hovering a mode previews it on the canvas.
    auto* menu = new QMenu(blend_);
    const auto groups = blendModeGroups();
    for (qsizetype g = 0; g < groups.size(); ++g) {
        if (g > 0) menu->addSeparator();
        for (BlendMode mode : groups[g]) {
            QAction* action = menu->addAction(blendModeName(mode));
            action->setData(int(mode));
            action->setCheckable(true);
        }
    }
    connect(menu, &QMenu::aboutToShow, this, [this, menu] {
        const Layer* layer = session_->activeLayer();
        for (QAction* action : menu->actions())
            if (!action->isSeparator()) action->setChecked(layer && action->data().toInt() == int(layer->blendMode));
    });
    connect(menu, &QMenu::hovered, this, [this](QAction* action) {
        if (!action->isSeparator()) session_->previewBlendMode(BlendMode(action->data().toInt()));
    });
    connect(menu, &QMenu::triggered, this, [this](QAction* action) { session_->setLayerBlendMode(BlendMode(action->data().toInt())); });
    // A chosen item's action runs as the menu finishes closing; clearing on the next turn lets it replace the
    // preview, and a cancelled menu simply goes back to the layer's own mode.
    connect(menu, &QMenu::aboutToHide, this, [this] { QTimer::singleShot(0, this, [this] { session_->previewBlendMode(std::nullopt); }); });
    blend_->setMenu(menu);
    blendRow->addWidget(blendLabel);
    blendRow->addWidget(blend_, 1);
    column->addWidget(blendRow_);

    opacityRow_ = new QWidget(box);
    auto* opacityRow = new QHBoxLayout(opacityRow_);
    opacityRow->setContentsMargins(0, 0, 0, 0);
    opacityRow->setSpacing(6);
    auto* opacityLabel = new ScrubLabel(tr("Opacity"), opacityRow_);
    opacityLabel->setObjectName(QStringLiteral("CaptionLabel"));
    opacityLabel->setToolTip(tr("Drag sideways to change the opacity"));
    connect(opacityLabel, &ScrubLabel::scrubStarted, session_, &EditorSession::beginOpacityEdit);
    connect(opacityLabel, &ScrubLabel::scrubbed, this, [this](double delta) {
        if (const Layer* layer = session_->activeLayer()) session_->setLayerOpacity(std::clamp(layer->opacity * 100 + delta, 0.0, 100.0) / 100);
    });
    connect(opacityLabel, &ScrubLabel::scrubFinished, session_, &EditorSession::finishOpacityEdit);
    opacity_ = new QSlider(Qt::Horizontal, opacityRow_);
    opacity_->setObjectName(QStringLiteral("OpacitySlider"));
    opacity_->setRange(0, 1000);
    opacity_->setToolTip(tr("Opacity"));
    connect(opacity_, &QSlider::sliderPressed, this, [this] {
        sliding_ = true;
        session_->beginOpacityEdit();
    });
    connect(opacity_, &QSlider::sliderReleased, this, [this] {
        sliding_ = false;
        session_->finishOpacityEdit();
    });
    connect(opacity_, &QSlider::valueChanged, this, [this](int value) {
        if (opacity_->signalsBlocked()) return;
        session_->setLayerOpacity(value / 1000.0);
    });
    auto* field = new StepField(opacityRow_);
    percent_ = field;
    percent_->setObjectName(QStringLiteral("PercentField"));
    percent_->setFixedWidth(token("size.layersPanel.percentField"));
    percent_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    percent_->setToolTip(tr("Opacity percent"));
    field->step = [this](int amount) {
        if (const Layer* layer = session_->activeLayer())
            session_->setLayerOpacity(std::clamp(std::round(layer->opacity * 100) + amount, 0.0, 100.0) / 100);
        syncOpacity();
    };
    connect(percent_, &QLineEdit::editingFinished, this, &LayersPanel::applyPercentage);
    auto* percentSign = new QLabel(QStringLiteral("%"), opacityRow_);
    percentSign->setObjectName(QStringLiteral("CaptionLabel"));
    opacityRow->addWidget(opacityLabel);
    opacityRow->addWidget(opacity_, 1);
    auto* percentBox = new QHBoxLayout;
    percentBox->setSpacing(2);
    percentBox->addWidget(percent_);
    percentBox->addWidget(percentSign);
    opacityRow->addLayout(percentBox);
    column->addWidget(opacityRow_);
    return box;
}

void LayersPanel::applyPercentage() {
    bool ok = false;
    const double value = percent_->text().trimmed().remove(QLatin1Char('%')).toDouble(&ok);
    if (ok && std::isfinite(value)) session_->setLayerOpacity(value / 100);
    syncOpacity();
}

void LayersPanel::syncOpacity() {
    const Layer* layer = session_->activeLayer();
    const double opacity = layer ? layer->opacity : 1.0;
    if (!sliding_) {
        const QSignalBlocker block(opacity_);
        opacity_->setValue(int(std::lround(opacity * 1000)));
    }
    if (!percent_->hasFocus()) percent_->setText(QString::number(std::lround(opacity * 100)));
}

QToolButton* LayersPanel::footerButton(int icon, const QString& tooltip) {
    auto* button = new QToolButton(this);
    button->setObjectName(QStringLiteral("LayersFooterButton"));
    button->setIcon(Icons::get(Icon(icon)));
    button->setIconSize(QSize(token("size.layersPanel.footerIcon"), token("size.layersPanel.footerIcon")));
    button->setFixedSize(token("size.layersPanel.footerButton"), token("size.layersPanel.footerButton"));
    button->setToolTip(tooltip);
    button->setFocusPolicy(Qt::NoFocus);
    connect(&Theme::instance(), &Theme::changed, button, [button, icon] { button->setIcon(Icons::get(Icon(icon))); });
    return button;
}

QWidget* LayersPanel::buildFooter() {
    auto* footer = new QWidget(this);
    footer->setObjectName(QStringLiteral("LayersFooter"));
    footer->setFixedHeight(token("size.layersPanel.footerHeight"));
    auto* row = new QHBoxLayout(footer);
    row->setContentsMargins(token("size.layersPanel.footerPaddingX"), 0, token("size.layersPanel.footerPaddingX"), 0);
    row->setSpacing(0);
    newLayer_ = footerButton(int(Icon::LayerNew), tr("New blank layer (Ctrl+Shift+N)"));
    newFolder_ = footerButton(int(Icon::FolderNew), tr("Group selected layers (Ctrl+G)"));
    mask_ = footerButton(int(Icon::Mask), tr("Add layer mask (Alt-click for a black mask)"));
    adjustment_ = footerButton(int(Icon::LayerAdjustment), tr("New adjustment layer"));
    filterLayer_ = footerButton(int(Icon::LayerFilter), tr("New filter layer"));
    effects_ = footerButton(int(Icon::LayerEffects), tr("Add layer effect"));
    delete_ = footerButton(int(Icon::Delete), tr("Delete selected layer"));
    connect(newLayer_, &QToolButton::clicked, session_, &EditorSession::addBlankLayer);
    connect(newFolder_, &QToolButton::clicked, session_, &EditorSession::groupSelectedLayers);
    connect(delete_, &QToolButton::clicked, this, [this] {
        if (session_->selectedEffect()) session_->removeSelectedEffect();
        else if (session_->isMaskSelected()) session_->deleteLayerMask();
        else session_->deleteSelectedLayers();
    });
    // These arrive with their parts of the port.
    // One click adds a mask, as Photoshop's button does: all white, or with Alt all black.
    connect(mask_, &QToolButton::clicked, this,
            [this] { session_->addLayerMask(!(QGuiApplication::queryKeyboardModifiers() & Qt::AltModifier)); });
    connect(adjustment_, &QToolButton::clicked, this,
            [this] { emit adjustmentMenuRequested(adjustment_->mapToGlobal(QPoint(0, adjustment_->height()))); });
    connect(filterLayer_, &QToolButton::clicked, this, [this] { emit unavailable(tr("Filter layers")); });
    // The effects menu, in the original's order; each opens its editor on the active layer.
    connect(effects_, &QToolButton::clicked, this, [this] {
        auto* menu = new QMenu(this);
        menu->setObjectName(QStringLiteral("LayerEffectsMenu"));
        menu->setAttribute(Qt::WA_DeleteOnClose);
        const LayerEffects current = session_->activeEffects();
        for (LayerEffectKind kind : {LayerEffectKind::Stroke, LayerEffectKind::Shadow, LayerEffectKind::InnerShadow,
                                     LayerEffectKind::OuterGlow, LayerEffectKind::InnerGlow, LayerEffectKind::ColorOverlay}) {
            QAction* action = menu->addAction(layerEffectName(kind) + QStringLiteral("…"));
            action->setEnabled(!current.contains(kind));
            connect(action, &QAction::triggered, session_, [this, kind] { session_->addEffect(kind); });
        }
        menu->popup(effects_->mapToGlobal(QPoint(0, effects_->height())));
    });
    for (QToolButton* button : {newLayer_, newFolder_, mask_, adjustment_, filterLayer_, effects_}) row->addWidget(button);
    row->addStretch(1);
    row->addWidget(delete_);
    return footer;
}

QWidget* LayersPanel::buildEmptyState() {
    auto* empty = new QWidget(this);
    auto* column = new QVBoxLayout(empty);
    column->setContentsMargins(16, 16, 16, 16);
    column->setSpacing(10);
    column->addStretch(1);
    emptyIcon_ = new QLabel(empty);
    emptyIcon_->setAlignment(Qt::AlignCenter);
    emptyTitle_ = new QLabel(empty);
    emptyTitle_->setObjectName(QStringLiteral("EmptyTitle"));
    emptyTitle_->setAlignment(Qt::AlignCenter);
    emptyDetail_ = new QLabel(empty);
    emptyDetail_->setObjectName(QStringLiteral("EmptyHint"));
    emptyDetail_->setAlignment(Qt::AlignCenter);
    emptyDetail_->setWordWrap(true);
    clearFilter_ = new QPushButton(tr("Clear All"), empty);
    connect(clearFilter_, &QPushButton::clicked, this, [this] {
        setSearching(false);
        model_->setKindFilter({});
    });
    column->addWidget(emptyIcon_);
    column->addWidget(emptyTitle_);
    column->addWidget(emptyDetail_);
    column->addWidget(clearFilter_, 0, Qt::AlignHCenter);
    column->addStretch(1);
    return empty;
}

void LayersPanel::refresh() {
    const auto& document = session_->document();
    const bool hasLayers = document && !document->layers.isEmpty();
    const bool noMatches = hasLayers && model_->isFiltering() && model_->rowCount() == 0;
    body_->setCurrentIndex(hasLayers && !noMatches ? 0 : 1);
    if (!hasLayers || noMatches) {
        const QColor muted = Theme::color(QStringLiteral("color.ink.muted"));
        Q_UNUSED(muted);
        emptyIcon_->setPixmap(Icons::get(noMatches ? Icon::FilterNone : Icon::Layers).pixmap(QSize(25, 25), devicePixelRatioF(), QIcon::Disabled));
        emptyTitle_->setText(noMatches ? tr("No layers match the filter.") : tr("No layers yet"));
        emptyDetail_->setText(noMatches ? QString()
                              : !document ? tr("Create a canvas or import a file.")
                                          : tr("Import a file or add a blank layer."));
        emptyDetail_->setVisible(!noMatches);
        clearFilter_->setVisible(noMatches);
    }

    const Layer* active = session_->activeLayer();
    searchButton_->setEnabled(hasLayers);
    filterButton_->setEnabled(hasLayers);
    blendRow_->setEnabled(session_->canEditAppearance());
    opacityRow_->setEnabled(session_->canEditOpacity());
    blend_->setText(blendModeName(active ? active->blendMode : BlendMode::Normal));
    syncOpacity();
    newLayer_->setEnabled(document.has_value());
    newFolder_->setEnabled(document.has_value());
    // Adjustment and filter layers and effects arrive with their parts of the port.
    mask_->setEnabled(session_->canEditMask() && !active->mask);
    adjustment_->setEnabled(document.has_value());
    filterLayer_->setEnabled(false);
    effects_->setEnabled(session_->canEditEffects());
    delete_->setEnabled(active != nullptr);
    delete_->setToolTip(session_->selectedEffect()                    ? tr("Delete %1").arg(layerEffectName(session_->selectedEffect()->kind))
                        : session_->isMaskSelected()                    ? tr("Delete layer mask")
                        : session_->selectedLayerIDs().size() > 1 ? tr("Delete selected layers")
                                                                  : tr("Delete selected layer"));
}

void LayersPanel::renameActiveLayer() { list_->renameActiveLayer(); }

} // namespace pe
