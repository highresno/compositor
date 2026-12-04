#include "ui/LayerList.h"
#include "document/Artboard.h"
#include "document/Symbols.h"

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/Vector.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"

#include <QApplication>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMenu>
#include <QContextMenuEvent>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <algorithm>
#include <cmath>

namespace pe {

namespace {

int token(const char* key) { return Theme::size(QString::fromLatin1(key)); }
QColor color(const char* key) { return Theme::color(QString::fromLatin1(key)); }

QString sizeLabel(const Layer& layer) {
    const QSizeF size = layer.transform.size;
    QString text = QStringLiteral("%1 × %2 px").arg(qRound(size.width())).arg(qRound(size.height()));
    if (layer.image.isNull() || layer.image.width() <= 0) return text;
    // Measured across the width, as the Transform bar's Scale field is.
    const double percent = size.width() / layer.image.width() * 100;
    if (std::abs(percent - 100) < 0.05) return text;
    QString number = QString::number(percent, 'f', 1);
    if (number.endsWith(QLatin1String(".0"))) number.chop(2);
    return text + QStringLiteral(" · ") + number + QLatin1Char('%');
}

} // namespace

LayerKind layerKind(const Layer& layer) {
    if (layer.isGroup) return LayerKind::Folder;
    if (layer.hasAdjustment()) return LayerKind::Adjustment;
    if (layer.hasText()) return LayerKind::Text;
    if (layer.hasShape()) return LayerKind::Shape;
    return LayerKind::Image;
}

// MARK: - Model

LayerListModel::LayerListModel(EditorSession* session, QObject* parent) : QAbstractListModel(parent), session_(session) {
    connect(session_, &EditorSession::documentChanged, this, &LayerListModel::reload);
    connect(session_, &EditorSession::layerListChanged, this, &LayerListModel::reload);
    connect(session_, &EditorSession::activeLayerChanged, this, [this] {
        if (!entries_.isEmpty()) emit dataChanged(index(0), index(int(entries_.size()) - 1));
    });
    reload();
}

void LayerListModel::reload() {
    beginResetModel();
    entries_.clear();
    if (const auto& document = session_->document()) {
        const bool filtering = isFiltering();
        // While a filter is on, folders list themselves opened, so layers in closed folders can be found too.
        const QList<LayerEntry> all = layerEntries(*document, true, filtering ? QSet<QUuid>() : session_->collapsedGroups());
        if (!filtering) {
            entries_ = all;
        } else {
            const QString query = search_.trimmed();
            QSet<QUuid> matched;
            for (const Layer& layer : document->layers) {
                const bool nameMatches = query.isEmpty() || layer.name.contains(query, Qt::CaseInsensitive);
                const bool kindMatches = kinds_.isEmpty() || kinds_.contains(layerKind(layer)) ||
                                         (kinds_.contains(LayerKind::Selected) && layer.id == document->activeLayerID);
                if (nameMatches && kindMatches) matched.insert(layer.id);
            }
            // A folder that matches brings everything inside it along.
            for (const LayerEntry& entry : all) {
                const Layer& layer = document->layers[entry.index];
                bool keep = matched.contains(layer.id);
                for (QUuid parent = layer.parentID; !keep && !parent.isNull();) {
                    keep = matched.contains(parent);
                    const Layer* folder = document->layer(parent);
                    parent = folder ? folder->parentID : QUuid();
                }
                if (keep) entries_.append(entry);
            }
        }
    }
    endResetModel();
}

void LayerListModel::setSearchText(const QString& text) {
    if (search_ == text) return;
    search_ = text;
    reload();
}

void LayerListModel::setKindFilter(const QSet<LayerKind>& kinds) {
    kinds_ = kinds;
    reload();
}

int LayerListModel::rowCount(const QModelIndex& parent) const { return parent.isValid() ? 0 : int(entries_.size()); }

const Layer* LayerListModel::layerAt(int row) const {
    const auto& document = session_->document();
    if (!document || row < 0 || row >= entries_.size()) return nullptr;
    const int index = entries_[row].index;
    return index >= 0 && index < document->layers.size() ? &document->layers[index] : nullptr;
}

int LayerListModel::rowOf(const QUuid& id) const {
    for (int row = 0; row < entries_.size(); ++row)
        if (const Layer* layer = layerAt(row); layer && layer->id == id) return row;
    return -1;
}

QVariant LayerListModel::data(const QModelIndex& index, int role) const {
    const Layer* layer = layerAt(index.row());
    if (!layer) return {};
    switch (role) {
    case Qt::DisplayRole:
    case Qt::EditRole: return layer->name;
    case Qt::AccessibleTextRole: return layer->name;
    case Qt::UserRole: return layer->id;
    default: return {};
    }
}

bool LayerListModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    const Layer* layer = layerAt(index.row());
    if (!layer || role != Qt::EditRole) return false;
    session_->renameLayer(layer->id, value.toString());
    return true;
}

Qt::ItemFlags LayerListModel::flags(const QModelIndex& index) const {
    return index.isValid() ? Qt::ItemIsEnabled | Qt::ItemIsEditable : Qt::NoItemFlags;
}

// MARK: - Thumbnails

QSize LayerThumbnails::fittedSize(QSize canvas, int box) {
    if (canvas.width() <= 0 || canvas.height() <= 0) return QSize(box, box);
    const double scale = double(box) / std::max(canvas.width(), canvas.height());
    return QSize(std::max(1, qRound(canvas.width() * scale)), std::max(1, qRound(canvas.height() * scale)));
}

QPixmap LayerThumbnails::layer(const Layer& layer, QSize canvas, int box, qreal dpr) {
    const QString cacheKey = layer.id.toString() + QStringLiteral(":layer:") + QString::number(box);
    const qint64 key = layer.image.cacheKey() ^ qint64(Theme::instance().mode() == ThemeMode::Light);
    auto found = cache_.constFind(cacheKey);
    if (found != cache_.constEnd() && found->key == key && found->transform == layer.transform && found->canvas == canvas &&
        found->dpr == dpr)
        return found->pixmap;

    const QSize points = fittedSize(canvas, box);
    QImage picture(points * dpr, QImage::Format_ARGB32_Premultiplied);
    QPainter painter(&picture);
    painter.fillRect(picture.rect(), color("color.thumbnail.checkerBase"));
    const double tile = token("size.layerRow.thumbnailChecker") * dpr;
    const QColor alternate = color("color.thumbnail.checkerAlternate");
    for (int row = 0; row * tile < picture.height(); ++row)
        for (int column = 0; column * tile < picture.width(); ++column)
            if ((row + column) % 2 == 0) painter.fillRect(QRectF(column * tile, row * tile, tile, tile), alternate);
    if (!layer.image.isNull() && canvas.width() > 0) {
        const double scale = double(picture.width()) / canvas.width();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setTransform(layerToDocument(layer.transform, layer.image.size()) * QTransform::fromScale(scale, scale));
        // Draw a small copy: thumbnails of huge layers stay quick.
        const QSize target = (layer.transform.size * scale).toSize().expandedTo(QSize(1, 1)) * 2;
        if (layer.image.width() > target.width() * 2 || layer.image.height() > target.height() * 2) {
            const QImage small = layer.image.scaled(target.boundedTo(layer.image.size()), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
            painter.drawImage(QRectF(QPointF(0, 0), QSizeF(layer.image.size())), small);
        } else {
            painter.drawImage(QPointF(0, 0), layer.image);
        }
    }
    painter.end();
    QPixmap pixmap = QPixmap::fromImage(picture);
    pixmap.setDevicePixelRatio(dpr);
    cache_.insert(cacheKey, Entry{key, layer.transform, canvas, dpr, pixmap});
    return pixmap;
}

QPixmap LayerThumbnails::mask(const Layer& layer, QSize canvas, int box, qreal dpr) {
    if (!layer.mask) return {};
    const QImage& pixels = layer.mask->pixels;
    const QString cacheKey = layer.id.toString() + QStringLiteral(":mask:") + QString::number(box);
    auto found = cache_.constFind(cacheKey);
    if (found != cache_.constEnd() && found->key == pixels.cacheKey() && found->transform == layer.transform &&
        found->canvas == canvas && found->dpr == dpr)
        return found->pixmap;

    // Past its pixels a mask carries on in its background, white or black, read from its edge (LayerMask.background).
    int total = 0, count = 0;
    for (int y = 0; y < pixels.height(); ++y) {
        const uchar* line = pixels.constScanLine(y);
        const int step = (y == 0 || y == pixels.height() - 1) ? 1 : std::max(1, pixels.width() - 1);
        for (int x = 0; x < pixels.width(); x += step) {
            total += line[x];
            ++count;
        }
    }
    const int background = count ? total / count : 255;
    const QSize points = fittedSize(canvas, box);
    QImage picture(points * dpr, QImage::Format_ARGB32_Premultiplied);
    picture.fill(QColor(background, background, background));
    if (!pixels.isNull() && canvas.width() > 0) {
        QPainter painter(&picture);
        const double scale = double(picture.width()) / canvas.width();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setTransform(layerToDocument(layer.transform, pixels.size()) * QTransform::fromScale(scale, scale));
        painter.drawImage(QPointF(0, 0), pixels);
    }
    QPixmap pixmap = QPixmap::fromImage(picture);
    pixmap.setDevicePixelRatio(dpr);
    cache_.insert(cacheKey, Entry{pixels.cacheKey(), layer.transform, canvas, dpr, pixmap});
    return pixmap;
}

// MARK: - Row geometry

LayerRowGeometry LayerRowGeometry::of(const QRect& row, const Layer& layer, int depth, QSize canvas) {
    LayerRowGeometry g;
    const int height = token("size.layerRow.height");
    const int middle = row.top() + height / 2;
    const int eyeWidth = token("size.layerRow.eyeWidth");
    g.eye = QRect(row.left() + token("size.layerRow.eyeLeft"), middle - 16, eyeWidth, 32);
    // A folder steps its contents in by the same distance a clipping mask does; the two add up.
    const int indent = std::min(depth, token("size.layerRow.maxIndentLevels")) * token("size.layerRow.indent") +
                       (layer.maskSourceID.isNull() ? 0 : token("size.layerRow.indent"));
    const int disclosure = token("size.layerRow.disclosure");
    g.disclosure = QRect(g.eye.right() + 1 + indent, middle - 12, disclosure, 24);
    const int box = token("size.layerRow.thumbnail");
    g.thumbnailSlot = QRect(g.disclosure.right() + 1 - 2, row.top(), box, height);
    // Pixel layers show the whole canvas; folders, adjustments and editable text keep a square icon.
    const bool framed = !layer.hasAdjustment() && !layer.isGroup && !layer.hasText();
    const QSize thumb = framed ? LayerThumbnails::fittedSize(canvas, box) : QSize(box, box);
    g.thumbnail = QRect(QPoint(g.thumbnailSlot.center().x() - thumb.width() / 2 + 1, middle - thumb.height() / 2), thumb);
    const bool hasMask = layer.mask.has_value();
    const bool linkable = hasMask && !layer.hasAdjustment() && !layer.isGroup;
    const int gap = linkable ? token("size.layerRow.maskGapLinked") : token("size.layerRow.maskGap");
    const int maskBox = token("size.layerRow.maskThumbnail");
    g.maskSlot = QRect(g.thumbnailSlot.right() + 1 + gap, row.top(), hasMask ? maskBox : 0, height);
    const QSize maskSize = LayerThumbnails::fittedSize(canvas, maskBox);
    g.mask = hasMask ? QRect(QPoint(g.maskSlot.center().x() - maskSize.width() / 2 + 1, middle - maskSize.height() / 2), maskSize) : QRect();
    // The chain between the thumbnails: a click links or unlinks the mask.
    g.link = linkable ? QRect(g.maskSlot.left() - 11, g.mask.center().y() - 10, 9, 20) : QRect();
    // A vector mask follows, drawn as its shape (Photoshop shows it after the pixel mask too).
    int slotEnd = g.maskSlot.left() + g.maskSlot.width();
    if (layer.extra.contains(QStringLiteral("vectorMask"))) {
        const QRect slot(slotEnd + token("size.layerRow.maskGap"), row.top(), maskBox, height);
        g.vectorMask = QRect(QPoint(slot.center().x() - maskSize.width() / 2 + 1, middle - maskSize.height() / 2), maskSize);
        slotEnd = slot.right() + 1;
    }
    const int textLeft = slotEnd + token("size.layerRow.textGap");
    const int textRight = row.right() - token("size.layerRow.paddingRight");
    const QFontMetrics nameMetrics(Theme::font(FontRole::LayerName));
    const QFontMetrics detailMetrics(Theme::font(FontRole::Caption));
    g.name = QRect(textLeft, row.top() + token("size.layerRow.nameTop"), std::max(0, textRight - textLeft), nameMetrics.height());
    g.details = QRect(textLeft, g.name.bottom() + 1 + token("size.layerRow.nameGap"), g.name.width(), detailMetrics.height());
    // The same step in as the row above them, so a clipped layer's effects sit under it.
    const int effectHeight = token("size.layerRow.effectHeight");
    const int eyeLeft = row.left() + token("size.layerRow.effectEyeLeft") + indent;
    int top = row.top() + height;
    for (LayerEffectKind kind : layerEffects(layer).kinds()) {
        const QRect line(row.left(), top, row.width(), effectHeight);
        const QRect eye(eyeLeft, top + 1, token("size.layerRow.eyeWidth"), effectHeight - 2);
        const int labelLeft = eye.right() + 1 + token("size.layerRow.effectLabelGap");
        g.effects.append({kind, line, eye, QRect(labelLeft, top, std::max(0, textRight - labelLeft), effectHeight)});
        top += effectHeight;
    }
    return g;
}

// MARK: - Delegate

LayerRowDelegate::LayerRowDelegate(EditorSession* session, LayerListModel* model, QObject* parent)
    : QStyledItemDelegate(parent), session_(session), model_(model) {}

QSize LayerRowDelegate::sizeHint(const QStyleOptionViewItem&, const QModelIndex& index) const {
    const Layer* layer = model_->layerAt(index.row());
    const int effects = layer ? int(layerEffects(*layer).kinds().size()) : 0;
    return QSize(100, token("size.layerRow.height") + effects * token("size.layerRow.effectHeight"));
}

void LayerRowDelegate::paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const Layer* layer = model_->layerAt(index.row());
    const auto& document = session_->document();
    if (!layer || !document) return;
    const LayerEntry entry = model_->entryAt(index.row());
    const QRect row = option.rect;
    const QSize canvas = document->size();
    const LayerRowGeometry g = LayerRowGeometry::of(row, *layer, entry.depth, canvas);
    const bool active = layer->id == document->activeLayerID;
    const bool selected = active || session_->selectedLayerIDs().contains(layer->id);
    const qreal dpr = painter->device() ? painter->device()->devicePixelRatioF() : 1.0;

    painter->save();
    if (selected) painter->fillRect(row, color("color.layer.selected"));
    // A faint hairline along the bottom of each row marks where one layer ends and the next begins.
    painter->fillRect(QRectF(row.left(), row.bottom() + 1 - 1.0 / dpr, row.width(), 1.0 / dpr), color("color.layer.rowEdge"));

    const QIcon::Mode iconMode = (option.state & QStyle::State_Enabled) ? QIcon::Normal : QIcon::Disabled;
    const int iconSize = token("size.layerRow.icon");
    const auto drawIcon = [&](Icon icon, const QRect& area, int side) {
        const QRect target(area.center().x() - side / 2 + 1, area.center().y() - side / 2 + 1, side, side);
        Icons::get(icon).paint(painter, target, Qt::AlignCenter, iconMode);
    };
    drawIcon(layer->visible ? Icon::Visible : Icon::Hidden, g.eye, iconSize);

    // Everything but the eye dims when the layer doesn't show on the canvas.
    if (!entry.visible) painter->setOpacity(token("size.layerRow.hiddenOpacityPercent") / 100.0);
    if (layer->isGroup) {
        const bool open = model_->isFiltering() || !session_->collapsedGroups().contains(layer->id);
        drawIcon(open ? Icon::ChevronDown : Icon::ChevronRight, g.disclosure, iconSize - 4);
    }

    const int radius = token("size.layerRow.thumbnailRadius");
    QPainterPath thumbPath;
    thumbPath.addRoundedRect(QRectF(g.thumbnail), radius, radius);
    if (layer->isGroup || layer->hasAdjustment() || layer->hasText()) {
        const Icon icon = layer->isGroup ? (artboard(*layer) ? Icon::ToolArtboard : Icon::Folder) : layer->hasAdjustment() ? Icon::LayerAdjustment : Icon::ToolType;
        drawIcon(icon, g.thumbnail, token("size.layerRow.thumbnail") - 14);
    } else {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setClipPath(thumbPath);
        painter->drawPixmap(g.thumbnail, thumbnails_.layer(*layer, canvas, token("size.layerRow.thumbnail"), dpr));
        painter->restore();
        if (layer->isSmartObject()) {
            // A smart object's badge in the thumbnail's corner, as Photoshop marks them.
            const int side = token("size.layerRow.smartBadge");
            const QRect badge(g.thumbnail.right() + 1 - side, g.thumbnail.bottom() + 1 - side, side, side);
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(Qt::NoPen);
            painter->setBrush(color("color.layer.smartBadge"));
            painter->drawRoundedRect(QRectF(badge), radius, radius);
            painter->restore();
            Icons::get(Icon::SmartObject).paint(painter, badge.adjusted(2, 2, -2, -2), Qt::AlignCenter, iconMode);
        }
    }
    if (!g.mask.isNull()) {
        QPainterPath maskPath;
        maskPath.addRoundedRect(QRectF(g.mask), radius, radius);
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        painter->setClipPath(maskPath);
        painter->drawPixmap(g.mask, thumbnails_.mask(*layer, canvas, token("size.layerRow.maskThumbnail"), dpr));
        painter->restore();
        if (!g.link.isNull() && layer->mask->linked) drawIcon(Icon::Link, g.link, 11);
        if (!layer->mask->enabled) {
            // A disabled mask is crossed out in red.
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setPen(QPen(color("color.danger"), 2));
            painter->drawLine(g.mask.bottomLeft() + QPoint(3, -3), g.mask.topRight() + QPoint(-3, 3));
            painter->restore();
        }
    }
    if (!g.vectorMask.isNull()) {
        if (const auto path = vectorMask(*layer); path && canvas.width() > 0) {
            QPainterPath frame;
            frame.addRoundedRect(QRectF(g.vectorMask), radius, radius);
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            painter->setClipPath(frame);
            painter->fillRect(g.vectorMask, color("color.vectorMask.outside"));
            const double scale = double(g.vectorMask.width()) / canvas.width();
            painter->translate(g.vectorMask.topLeft());
            painter->scale(scale, scale);
            painter->fillPath(path->painterPath(), color("color.vectorMask.inside"));
            painter->restore();
            if (!vectorMaskEnabled(*layer)) {
                painter->save();
                painter->setRenderHint(QPainter::Antialiasing);
                painter->setPen(QPen(color("color.danger"), 2));
                painter->drawLine(g.vectorMask.bottomLeft() + QPoint(3, -3), g.vectorMask.topRight() + QPoint(-3, 3));
                painter->restore();
            }
        }
    }
    // The active layer's thumbnail (or its mask, when that's the paint target) is outlined in the accent color, when
    // it's the only one selected.
    if (active && session_->selectedLayerIDs().size() == 1) {
        const QRect target = session_->isMaskSelected() && !g.mask.isNull() ? g.mask : g.thumbnail;
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const int border = token("size.layerRow.selectionBorder");
        painter->setPen(QPen(color("color.accent"), border));
        painter->setBrush(Qt::NoBrush);
        painter->drawRoundedRect(QRectF(target).adjusted(border / 2.0, border / 2.0, -border / 2.0, -border / 2.0), radius, radius);
        painter->restore();
    }

    // Name, and under it the size, or what the layer is.
    painter->setPen(color("color.ink"));
    painter->setFont(Theme::font(FontRole::LayerName));
    const QString name = (layer->maskSourceID.isNull() ? QString() : QStringLiteral("↳ ")) + layer->name.simplified();
    painter->drawText(g.name, Qt::AlignLeft | Qt::AlignVCenter, painter->fontMetrics().elidedText(name, Qt::ElideRight, g.name.width()));
    QString details = layer->hasText()         ? QStringLiteral("Text · Double-click to edit")
                      : layer->hasAdjustment() ? QStringLiteral("Adjustment · Double-click to edit")
                      : layer->isSmartObject() ? QStringLiteral("Smart Object · Double-click to edit")
                      : layer->isGroup         ? (artboard(*layer) ? QStringLiteral("Artboard") : !Symbols::symbolID(*layer).isEmpty() ? QStringLiteral("Symbol") : QStringLiteral("Folder"))
                                               : sizeLabel(*layer);
    if (!layer->maskSourceID.isNull()) {
        const Layer* base = document->layer(layer->maskSourceID);
        details = QStringLiteral("Clipped to %1").arg(base ? base->name : QStringLiteral("Missing source"));
    }
    painter->setPen(color("color.ink.muted"));
    painter->setFont(Theme::font(FontRole::Caption));
    painter->drawText(g.details, Qt::AlignLeft | Qt::AlignVCenter, painter->fontMetrics().elidedText(details, Qt::ElideRight, g.details.width()));
    // Its effects: the selected one tinted, a hidden one's name dimmed.
    if (!g.effects.isEmpty()) {
        const LayerEffects effects = layerEffects(*layer);
        const auto selectedEffect = session_->selectedEffect();
        for (const LayerRowGeometry::EffectRow& effect : g.effects) {
            if (selectedEffect && selectedEffect->layerID == layer->id && selectedEffect->kind == effect.kind)
                painter->fillRect(effect.row, color("color.layer.effectSelected"));
            const bool enabled = effects.isEnabled(effect.kind);
            drawIcon(enabled ? Icon::Visible : Icon::Hidden, effect.eye, iconSize - 2);
            painter->setPen(color(enabled ? "color.ink" : "color.ink.muted"));
            painter->drawText(effect.label, Qt::AlignLeft | Qt::AlignVCenter,
                              painter->fontMetrics().elidedText(layerEffectName(effect.kind), Qt::ElideRight, effect.label.width()));
        }
    }
    painter->restore();
}

QWidget* LayerRowDelegate::createEditor(QWidget* parent, const QStyleOptionViewItem&, const QModelIndex&) const {
    auto* field = new QLineEdit(parent);
    field->setObjectName(QStringLiteral("LayerRenameField"));
    field->setFont(Theme::font(FontRole::LayerName));
    field->setFrame(false);
    return field;
}

void LayerRowDelegate::updateEditorGeometry(QWidget* editor, const QStyleOptionViewItem& option, const QModelIndex& index) const {
    const Layer* layer = model_->layerAt(index.row());
    const auto& document = session_->document();
    if (!layer || !document) return;
    const LayerRowGeometry g = LayerRowGeometry::of(option.rect, *layer, model_->entryAt(index.row()).depth, document->size());
    editor->setGeometry(g.name.adjusted(-3, -2, 0, 2));
}

// MARK: - View

LayerListView::LayerListView(EditorSession* session, LayerListModel* model, QWidget* parent)
    : QListView(parent), session_(session), model_(model) {
    setObjectName(QStringLiteral("LayerList"));
    setModel(model);
    setItemDelegate(new LayerRowDelegate(session, model, this));
    setSelectionMode(QAbstractItemView::NoSelection);
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setUniformItemSizes(false); // A layer's effects make its row taller.
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setFrameShape(QFrame::NoFrame);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    viewport()->setAutoFillBackground(false);
    connect(&Theme::instance(), &Theme::changed, this, [this] {
        static_cast<LayerRowDelegate*>(itemDelegate())->clearThumbnails();
        viewport()->update();
    });
    connect(session_, &EditorSession::activeLayerChanged, this, &LayerListView::scrollToActive);
    connect(session_, &EditorSession::effectsChanged, viewport(), qOverload<>(&QWidget::update));
    connect(model_, &QAbstractItemModel::modelReset, this, &LayerListView::scrollToActive);
}

void LayerListView::scrollToActive() {
    const auto& document = session_->document();
    if (!document || dragging_ || swiping_) return;
    const int row = model_->rowOf(document->activeLayerID);
    if (row >= 0) scrollTo(model_->index(row), QAbstractItemView::EnsureVisible);
}

void LayerListView::renameActiveLayer() {
    const auto& document = session_->document();
    if (!document) return;
    const int row = model_->rowOf(document->activeLayerID);
    if (row < 0) return;
    scrollTo(model_->index(row));
    edit(model_->index(row));
    if (auto* field = qobject_cast<QLineEdit*>(indexWidget(model_->index(row)))) field->selectAll();
}

std::optional<std::pair<QUuid, LayerEffectKind>> LayerListView::effectAt(const QPoint& point, bool* onEye) const {
    const QModelIndex index = indexAt(point);
    const Layer* layer = model_->layerAt(index.row());
    if (!layer || !session_->document()) return std::nullopt;
    const LayerRowGeometry g = LayerRowGeometry::of(visualRect(index), *layer, model_->entryAt(index.row()).depth, session_->document()->size());
    for (const LayerRowGeometry::EffectRow& effect : g.effects)
        if (effect.row.contains(point)) {
            if (onEye) *onEye = effect.eye.contains(point);
            return std::pair(layer->id, effect.kind);
        }
    return std::nullopt;
}

void LayerListView::mousePressEvent(QMouseEvent* event) {
    setFocus(Qt::MouseFocusReason);
    const QModelIndex index = indexAt(event->position().toPoint());
    const Layer* layer = model_->layerAt(index.row());
    if (event->button() != Qt::LeftButton || !layer || !session_->document()) {
        QListView::mousePressEvent(event);
        return;
    }
    // Alt-click along the bottom edge of a row clips it to the layer below, or releases it (a fixed strip, so a row
    // listing effects keeps the rest of itself for Alt-dragging them).
    if ((event->modifiers() & Qt::AltModifier) && !(event->modifiers() & Qt::ControlModifier) && !layer->isGroup) {
        const QRect row = visualRect(index);
        if (event->position().y() >= row.bottom() - std::min(10, row.height() / 3)) {
            session_->selectLayers({layer->id}, layer->id);
            if (session_->canToggleSelectedClipping()) session_->toggleSelectedClipping();
            return;
        }
    }
    // An effect row: its eye shows or hides it; a click selects it; Alt-drag copies it onto another layer.
    bool onEye = false;
    if (const auto effect = effectAt(event->position().toPoint(), &onEye)) {
        if (onEye) session_->toggleEffect(effect->second, effect->first);
        else if ((event->modifiers() & Qt::AltModifier) && session_->canEditLayers()) effectDrag_ = effect;
        else session_->selectEffect(effect->second, effect->first);
        return;
    }
    session_->clearEffectSelection();
    const LayerRowGeometry g = LayerRowGeometry::of(visualRect(index), *layer, model_->entryAt(index.row()).depth, session_->document()->size());
    const QPoint point = event->position().toPoint();
    if (g.eye.contains(point)) {
        const QUuid id = layer->id;
        if (const auto visible = session_->beginVisibilitySwipe(id)) {
            swiping_ = true;
            swipeVisible_ = *visible;
        }
        return;
    }
    if (layer->isGroup && g.disclosure.contains(point)) {
        if (!model_->isFiltering()) session_->toggleGroupExpansion(layer->id);
        return;
    }
    // Ctrl-click on a thumbnail loads a selection: the layer's pixels, or the mask's black areas. Shift adds to the
    // selection, Alt subtracts from it.
    if (event->modifiers() & Qt::ControlModifier) {
        const pe::SelectionMode mode = (event->modifiers() & Qt::AltModifier)     ? pe::SelectionMode::Subtract
                                   : (event->modifiers() & Qt::ShiftModifier) ? pe::SelectionMode::Add
                                                                               : pe::SelectionMode::Replace;
        if (!g.mask.isNull() && g.mask.adjusted(-2, -2, 2, 2).contains(point)) {
            session_->loadMaskSelection(layer->id, mode);
            return;
        }
        if (g.thumbnail.contains(point) && !layer->isGroup) {
            session_->loadLayerSelection(layer->id, mode);
            return;
        }
    }
    if (!g.link.isNull() && g.link.adjusted(-2, 0, 2, 0).contains(point)) {
        session_->toggleMaskLink(layer->id);
        return;
    }
    if (!g.mask.isNull() && g.mask.adjusted(-2, -2, 2, 2).contains(point) && (event->modifiers() & Qt::AltModifier)) {
        maskDrag_ = layer->id;
        maskDragStart_ = point;
        return;
    }
    // The mask thumbnail makes the mask the target; Shift-click turns it off or on.
    if (!g.mask.isNull() && g.mask.adjusted(-2, -2, 2, 2).contains(point) && !(event->modifiers() & Qt::ControlModifier)) {
        session_->selectLayerTarget(layer->id, true);
        if (event->modifiers() & Qt::ShiftModifier) session_->toggleLayerMask();
        return;
    }
    // The layer's own thumbnail makes its pixels the target again.
    if (g.thumbnail.contains(point) && !(event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)))
        session_->selectLayerTarget(layer->id, false);
    pressPosition_ = point;
    pressedLayer_ = layer->id;
    if (event->modifiers() & Qt::ControlModifier) {
        session_->toggleLayerSelection(layer->id);
        pressedLayer_ = QUuid();
    } else if ((event->modifiers() & Qt::ShiftModifier) && session_->activeLayer()) {
        // Everything listed between the active layer and this one.
        const int from = model_->rowOf(session_->activeLayer()->id);
        const int to = index.row();
        QSet<QUuid> range = session_->selectedLayerIDs();
        for (int row = std::min(from, to); row <= std::max(from, to); ++row)
            if (const Layer* inRange = model_->layerAt(row)) range.insert(inRange->id);
        session_->selectLayers(range, layer->id);
        pressedLayer_ = QUuid();
    } else if (!session_->selectedLayerIDs().contains(layer->id) || session_->selectedLayerIDs().size() == 1) {
        session_->selectLayers({layer->id}, layer->id);
    }
}

void LayerListView::mouseMoveEvent(QMouseEvent* event) {
    const QPoint point = event->position().toPoint();
    if (effectDrag_) {
        const Layer* target = model_->layerAt(indexAt(point).row());
        setCursor(target && session_->canCopyEffect(effectDrag_->second, effectDrag_->first, target->id) ? Qt::DragCopyCursor : Qt::ForbiddenCursor);
        return;
    }
    if (!maskDrag_.isNull()) {
        if ((point - maskDragStart_).manhattanLength() >= QApplication::startDragDistance()) {
            const Layer* target = model_->layerAt(indexAt(point).row());
            setCursor(target && session_->canCopyMask(maskDrag_, target->id) ? Qt::DragCopyCursor : Qt::ForbiddenCursor);
        }
        return;
    }
    if (swiping_) {
        // Every eye passed over takes the state the first one got.
        if (const Layer* layer = model_->layerAt(indexAt(point).row())) session_->setVisibilityInSwipe(layer->id, swipeVisible_);
        return;
    }
    if (!pressedLayer_.isNull() && (event->buttons() & Qt::LeftButton)) {
        if (!dragging_ && (point - pressPosition_).manhattanLength() >= QApplication::startDragDistance()) {
            dragging_ = true;
            setCursor(Qt::ClosedHandCursor);
        }
        if (dragging_) {
            setCursor((event->modifiers() & Qt::AltModifier) ? Qt::DragCopyCursor : Qt::ClosedHandCursor);
            drop_ = dropTarget(point);
            // Near the top or bottom edge the list scrolls along.
            const int edge = token("size.layerRow.height") / 2;
            if (point.y() < edge) verticalScrollBar()->setValue(verticalScrollBar()->value() - 8);
            else if (point.y() > viewport()->height() - edge) verticalScrollBar()->setValue(verticalScrollBar()->value() + 8);
            viewport()->update();
        }
        return;
    }
    QListView::mouseMoveEvent(event);
}

void LayerListView::mouseReleaseEvent(QMouseEvent* event) {
    if (const QUuid source = std::exchange(maskDrag_, QUuid()); !source.isNull()) {
        unsetCursor();
        const QPoint point = event->position().toPoint();
        if ((point - maskDragStart_).manhattanLength() < QApplication::startDragDistance()) {
            session_->toggleMaskAlone(source);
        } else if (const Layer* target = model_->layerAt(indexAt(point).row())) {
            session_->copyMask(source, target->id);
        }
        return;
    }
    if (const auto effect = std::exchange(effectDrag_, std::nullopt)) {
        unsetCursor();
        const Layer* target = model_->layerAt(indexAt(event->position().toPoint()).row());
        if (target && target->id != effect->first) session_->copyEffect(effect->second, effect->first, target->id);
        else session_->selectEffect(effect->second, effect->first); // Let go without a drag: a plain click.
        return;
    }
    if (swiping_) {
        swiping_ = false;
        session_->endVisibilitySwipe();
        return;
    }
    if (dragging_ && !viewport()->rect().contains(event->position().toPoint())) {
        // Out of the list: maybe onto another project.
        const QUuid moving = pressedLayer_;
        QList<QUuid> ids = session_->selectedLayerIDs().contains(moving) ? QList<QUuid>() : QList<QUuid>{moving};
        if (ids.isEmpty())
            for (const Layer& layer : session_->document()->layers)
                if (session_->selectedLayerIDs().contains(layer.id)) ids.append(layer.id);
        drop_ = {};
        finishDrag(false);
        emit layersDroppedOutside(ids, event->globalPosition().toPoint());
        QListView::mouseReleaseEvent(event);
        return;
    }
    if (dragging_) {
        drop_ = dropTarget(event->position().toPoint());
        dropCopies_ = event->modifiers() & Qt::AltModifier;
    } else if (!pressedLayer_.isNull() && session_->selectedLayerIDs().size() > 1) {
        // A plain click inside a multiple selection chooses just that layer once the button comes up without a drag.
        session_->selectLayers({pressedLayer_}, pressedLayer_);
    }
    finishDrag(dragging_);
    QListView::mouseReleaseEvent(event);
}

void LayerListView::finishDrag(bool drop) {
    const QUuid moving = pressedLayer_;
    const DropTarget target = drop_;
    dragging_ = false;
    pressedLayer_ = QUuid();
    drop_ = {};
    unsetCursor();
    viewport()->update();
    if (!drop || !target.valid) return;
    // Alt held as it's let go: a copy goes there instead.
    if (std::exchange(dropCopies_, false)) session_->duplicateLayerTo(moving, target.parent, target.above, target.atBottom);
    else session_->placeLayer(moving, target.parent, target.above, target.atBottom);
}

void LayerListView::leaveEvent(QEvent* event) {
    QListView::leaveEvent(event);
}

LayerListView::DropTarget LayerListView::dropTarget(const QPoint& position) const {
    DropTarget target;
    const auto& document = session_->document();
    if (!document || pressedLayer_.isNull() || model_->rowCount() == 0) return target;
    int row = indexAt(position).row();
    const int rowHeight = token("size.layerRow.height");
    bool below = false;
    double fraction = 0.5;
    if (row < 0) {
        // Past the last row: under the bottom layer.
        row = model_->rowCount() - 1;
        below = true;
        fraction = 1;
    } else {
        const QRect rect = visualRect(model_->index(row));
        fraction = double(position.y() - rect.top()) / rect.height();
        below = fraction >= 0.5;
    }
    const Layer* layer = model_->layerAt(row);
    if (!layer) return target;
    const LayerEntry entry = model_->entryAt(row);
    const QRect rect = visualRect(model_->index(row));
    const bool folderOpen = layer->isGroup && (model_->isFiltering() || !session_->collapsedGroups().contains(layer->id));

    if (layer->isGroup && fraction > 0.25 && fraction < 0.75) {
        // Onto a folder: in, on top of its contents.
        target.parent = layer->id;
        target.folderRow = row;
    } else if (!below) {
        target.parent = layer->parentID;
        target.above = layer->id;
        target.lineY = rect.top();
        target.lineDepth = entry.depth;
    } else if (layer->isGroup && folderOpen && !document->descendantIDs(layer->id).isEmpty()) {
        // Between an open folder and its first row: into the folder, on top.
        target.parent = layer->id;
        target.lineY = rect.bottom() + 1;
        target.lineDepth = entry.depth + 1;
    } else {
        // Under this layer, among its siblings.
        target.parent = layer->parentID;
        target.lineY = rect.bottom() + 1;
        target.lineDepth = entry.depth;
        const int index = document->indexOf(layer->id);
        int siblingBelow = -1;
        for (int i = index - 1; i >= 0; --i)
            if (document->layers[i].parentID == layer->parentID) {
                siblingBelow = i;
                break;
            }
        if (siblingBelow >= 0) target.above = document->layers[siblingBelow].id;
        else target.atBottom = true;
    }
    Q_UNUSED(rowHeight);
    target.valid = target.above != pressedLayer_ && session_->canPlaceLayer(pressedLayer_, target.parent);
    return target;
}

void LayerListView::paintEvent(QPaintEvent* event) {
    QListView::paintEvent(event);
    if (!dragging_ || !drop_.valid) return;
    QPainter painter(viewport());
    painter.setRenderHint(QPainter::Antialiasing);
    const QColor accent = color("color.layer.dropLine");
    if (drop_.folderRow >= 0) {
        const QRect rect = visualRect(model_->index(drop_.folderRow)).adjusted(2, 2, -2, -2);
        painter.setPen(QPen(accent, 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(rect, 5, 5);
    } else {
        const int indent = 4 + std::min(drop_.lineDepth, token("size.layerRow.maxIndentLevels")) * token("size.layerRow.indent");
        painter.fillRect(QRect(indent, std::max(0, drop_.lineY - 1), viewport()->width() - indent - 4, 2), accent);
    }
}

void LayerListView::mouseDoubleClickEvent(QMouseEvent* event) {
    // Double-click an effect to edit it.
    bool onEye = false;
    if (const auto effect = effectAt(event->position().toPoint(), &onEye)) {
        if (!onEye) session_->selectEffect(effect->second, effect->first, true);
        return;
    }
    const QModelIndex index = indexAt(event->position().toPoint());
    const Layer* layer = model_->layerAt(index.row());
    if (!layer || !session_->document()) return;
    const LayerRowGeometry g = LayerRowGeometry::of(visualRect(index), *layer, model_->entryAt(index.row()).depth, session_->document()->size());
    const QPoint point = event->position().toPoint();
    if (g.eye.contains(point) || g.disclosure.contains(point)) return;
    if (layer->hasAdjustment() && (g.thumbnail.contains(point) || g.details.contains(point))) {
        session_->selectLayers({layer->id}, layer->id);
        emit editAdjustmentRequested(layer->id);
    } else if (layer->isSmartObject() && (g.thumbnail.contains(point) || g.details.contains(point))) {
        // A smart object's contents open in a tab of their own.
        session_->selectLayers({layer->id}, layer->id);
        emit editSmartObjectRequested(layer->id);
    } else if (liveText(*layer) && (g.thumbnail.contains(point) || g.details.contains(point))) {
        // Text opens for typing on the canvas.
        session_->selectLayers({layer->id}, layer->id);
        emit editTextRequested(layer->id);
    } else if (g.name.united(g.details).contains(point)) {
        session_->selectLayers({layer->id}, layer->id);
        renameActiveLayer();
    } else if (layer->isGroup && g.thumbnail.contains(point) && !model_->isFiltering()) {
        session_->toggleGroupExpansion(layer->id);
    }
}

// Right-click: the row is selected first (its mask, when on the mask thumbnail), then its menu, in the original's order.
void LayerListView::contextMenuEvent(QContextMenuEvent* event) {
    const QModelIndex index = indexAt(event->pos());
    const Layer* layer = model_->layerAt(index.row());
    if (!layer || !session_->document()) return;
    const LayerRowGeometry g = LayerRowGeometry::of(visualRect(index), *layer, model_->entryAt(index.row()).depth, session_->document()->size());
    const QUuid id = layer->id;
    const bool onMask = !g.mask.isNull() && g.mask.adjusted(-2, -2, 2, 2).contains(event->pos());
    if (session_->selectedLayerIDs().contains(id) && !onMask && !g.thumbnail.contains(event->pos()))
        session_->selectLayers(session_->selectedLayerIDs(), id);
    else
        session_->selectLayerTarget(id, onMask);
    const bool isGroup = layer->isGroup;

    auto* menu = new QMenu(this);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    menu->setObjectName(QStringLiteral("LayerContextMenu"));
    const auto item = [menu](const QString& title, bool enabled, auto slot) {
        QAction* action = menu->addAction(title);
        action->setEnabled(enabled);
        QObject::connect(action, &QAction::triggered, menu, slot);
        return action;
    };
    EditorSession* session = session_;
    const bool editable = session->canEditLayers() && session->activeLayer();
    const bool single = session->selectedLayerIDs().size() == 1;
    item(tr("Duplicate Layer"), editable, [session] { session->duplicateLayers(session->selectedLayerIDs().values()); });
    item(tr("Rename…"), editable && single, [this] { renameActiveLayer(); });
    const QString deleteTitle = session->isMaskSelected() ? tr("Delete Mask") : !single ? tr("Delete Selected Layers") : tr("Delete Layer");
    item(deleteTitle, editable, [session] {
        if (session->isMaskSelected()) session->deleteLayerMask();
        else session->deleteSelectedLayers();
    });
    menu->addSeparator();
    item(session->releasesSelectedClipping() ? tr("Release Clipping Mask") : tr("Create Clipping Mask"), session->canToggleSelectedClipping(),
         [session] { session->toggleSelectedClipping(); });
    item(tr("Group Selected Layers"), editable, [session] { session->groupSelectedLayers(); });
    // A folder right-clicked can be ungrouped: its layers stay where they are, and the folder goes.
    if (isGroup) item(tr("Ungroup Layers"), session->canUngroupLayers(), [session] { session->ungroupLayers(); });
    item(tr("Move Out of Folder"), editable && !session->activeLayer()->parentID.isNull(), [session] { session->moveActiveLayerOutOfGroup(); });
    menu->addSeparator();
    // Smart objects: the selected layers into one; a smart object's contents opened, copied apart or made pixels.
    item(tr("Convert to Smart Object"), session->canConvertToSmartObject(), [session] { session->convertToSmartObject(); });
    if (const Layer* smart = session->smartObjectLayer()) {
        const QUuid smartID = smart->id;
        item(tr("Edit Contents"), true, [this, smartID] { emit editSmartObjectRequested(smartID); });
        item(tr("New Smart Object via Copy"), true, [session] { session->newSmartObjectViaCopy(); });
        item(tr("Rasterize Layer"), true, [session] { session->rasterizeSmartObject(); });
    }
    menu->addSeparator();
    const bool toSixteen = session->canConvertToSixteenBit(), toEight = session->canConvertToEightBit();
    if (toSixteen || !toEight) item(tr("Convert to 16-Bit"), toSixteen, [session] { session->convertLayers(true); });
    if (toEight) item(tr("Convert to 8-Bit"), true, [session] { session->convertLayers(false); });
    menu->addSeparator();
    const bool hasMask = session->activeLayer() && session->activeLayer()->mask.has_value();
    QMenu* addMask = menu->addMenu(tr("Add Mask"));
    addMask->setEnabled(session->canEditMask() && !hasMask);
    connect(addMask->addAction(tr("Reveal All (White)")), &QAction::triggered, menu, [session] { session->addLayerMask(true); });
    connect(addMask->addAction(tr("Hide All (Black)")), &QAction::triggered, menu, [session] { session->addLayerMask(false); });
    item(hasMask && !session->activeLayer()->mask->enabled ? tr("Enable Mask") : tr("Disable Mask"), session->canEditMask() && hasMask,
         [session] { session->toggleLayerMask(); });
    const Layer* maskOwner = session->activeLayer();
    const bool linkable = hasMask && !maskOwner->isGroup && !maskOwner->hasAdjustment();
    item(linkable && !maskOwner->mask->linked ? tr("Link Mask") : tr("Unlink Mask"), session->canEditLayers() && linkable,
         [session] { if (const Layer* layer = session->activeLayer()) session->toggleMaskLink(layer->id); });
    item(tr("Delete Mask"), session->canEditMask() && hasMask, [session] { session->deleteLayerMask(); });
    menu->addSeparator();
    const bool allHidden = std::all_of(session->selectedLayerIDs().cbegin(), session->selectedLayerIDs().cend(), [session](const QUuid& selected) {
        const Layer* candidate = session->document()->layer(selected);
        return candidate && !candidate->visible;
    });
    item(!single ? (allHidden ? tr("Show Layers") : tr("Hide Layers")) : allHidden ? tr("Show Layer") : tr("Hide Layer"), editable,
         [session] { session->toggleSelectedLayersVisibility(); });
    menu->addSeparator();
    item(single ? tr("Export Layer as PNG…") : tr("Export Layers as PNGs…"), editable, [this] { emit exportLayersRequested(); });
    menu->popup(event->globalPos());
}

void LayerListView::keyPressEvent(QKeyEvent* event) {
    const auto& document = session_->document();
    if (!document) return QListView::keyPressEvent(event);
    const int row = model_->rowOf(document->activeLayerID);
    switch (event->key()) {
    case Qt::Key_Up:
    case Qt::Key_Down: {
        const int next = std::clamp(row + (event->key() == Qt::Key_Up ? -1 : 1), 0, model_->rowCount() - 1);
        if (const Layer* layer = model_->layerAt(next)) session_->selectLayers({layer->id}, layer->id);
        return;
    }
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (session_->selectedEffect()) session_->removeSelectedEffect();
        else if (session_->isMaskSelected()) session_->deleteLayerMask();
        else session_->deleteSelectedLayers();
        return;
    case Qt::Key_F2:
    case Qt::Key_Return:
    case Qt::Key_Enter:
        renameActiveLayer();
        return;
    case Qt::Key_Escape:
        if (dragging_) {
            finishDrag(false);
            return;
        }
        break;
    default: break;
    }
    // Letters go on to the window, where they choose tools.
    event->ignore();
}

} // namespace pe
