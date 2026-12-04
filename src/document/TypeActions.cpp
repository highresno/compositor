// The Type tool on the session (TypeTool.swift, from Compositor, MIT).

#include "document/EditorSession.h"

#include <QFontMetricsF>
#include <QTextDocument>
#include <cmath>
#include <numbers>

namespace pe {

namespace {

// The layer's upper-left corner on the canvas, after its rotation and flips.
QPointF anchorOf(const LayerTransform& t) {
    const double angle = t.rotation * std::numbers::pi / 180;
    const QPointF local((t.flipX ? 1 : -1) * t.size.width() / 2, (t.flipY ? 1 : -1) * t.size.height() / 2);
    return t.center() + QPointF(local.x() * std::cos(angle) - local.y() * std::sin(angle), local.x() * std::sin(angle) + local.y() * std::cos(angle));
}

} // namespace

void EditorSession::beginText(QPointF point, bool newLayer) {
    if (!canEditLayers() || textDraft_ || !std::isfinite(point.x()) || !std::isfinite(point.y())) return;
    commitTransform();
    // A click on text edits it: the topmost visible text layer under the point.
    const Layer* target = nullptr;
    if (!newLayer)
        for (auto it = document_->layers.crbegin(); it != document_->layers.crend(); ++it) {
            if (!document_->isEffectivelyVisible(*it) || !liveText(*it)) continue;
            const LayerTransform& t = it->transform;
            const double angle = -t.rotation * std::numbers::pi / 180;
            const QPointF d = point - t.center();
            const QPointF local(d.x() * std::cos(angle) - d.y() * std::sin(angle), d.x() * std::sin(angle) + d.y() * std::cos(angle));
            if (std::abs(local.x()) <= t.size.width() / 2 && std::abs(local.y()) <= t.size.height() / 2) {
                target = &*it;
                break;
            }
        }
    if (target) {
        selectLayers({target->id}, target->id);
        textDraft_ = TextDraft{target->id, target->transform.origin, target->transform, *liveText(*target)};
        textDraft_->selectionStart = int(textDraft_->style.content.size());
        emit textChanged();
        emit canvasPreviewChanged();
        return;
    }
    TextStyle style = textDefaults_;
    style.content.clear();
    style.colorRuns.clear();
    style.fontRuns.clear();
    style.boxSize.reset();
    // New text starts in the foreground color, as every tool that lays down color does.
    if (!isMaskSelected()) style.color = foregroundColor();
    // The first baseline on the pointer: a line height down less the font's descent, inside the padding.
    QTextDocument document;
    layoutText(document, style);
    const double baseline = TextStyle::padding + style.lineHeight() - QFontMetricsF(document.defaultFont()).descent();
    textDraft_ = TextDraft{QUuid(), QPointF(point.x() - TextStyle::padding, point.y() - baseline), std::nullopt, style};
    emit textChanged();
    emit canvasPreviewChanged();
}

void EditorSession::beginTextInRect(const QRectF& rect) {
    if (!canEditLayers() || textDraft_ || !rect.isValid()) return;
    const QSizeF box(std::max(16.0, std::round(rect.width())), std::max(16.0, std::round(rect.height())));
    if (box.width() > DocumentLimits::maxSide || box.height() > DocumentLimits::maxSide) {
        emit paintRefused(tr("That text box is too large."));
        return;
    }
    beginText(rect.topLeft(), true);
    if (!textDraft_) return;
    // A dragged box is exactly where it was drawn.
    textDraft_->origin = rect.topLeft();
    textDraft_->style.boxSize = box;
    emit textChanged();
}

void EditorSession::editActiveText() {
    const Layer* layer = activeLayer();
    if (!canEditLayers() || textDraft_ || !layer) return;
    const auto style = liveText(*layer);
    if (!style) return;
    commitTransform();
    textDraft_ = TextDraft{layer->id, layer->transform.origin, layer->transform, *style};
    textDraft_->selectionStart = int(style->content.size());
    emit textChanged();
    emit canvasPreviewChanged();
}

bool EditorSession::finishText() {
    if (!textDraft_) return true;
    const TextDraft draft = *textDraft_;
    if (!draft.style.isValid() || !canEditLayers()) return false;
    // New text with nothing typed makes nothing.
    if (draft.layerID.isNull() && draft.style.content.trimmed().isEmpty()) {
        cancelText();
        return true;
    }
    QImage image = textImage(draft.style);
    if (image.isNull()) {
        emit paintRefused(tr("That text is too large."));
        return false;
    }
    textDraft_.reset();
    if (!draft.layerID.isNull()) {
        const Layer* layer = document_->layer(draft.layerID);
        const auto before = layer ? liveText(*layer) : std::nullopt;
        if (layer && before && *before != draft.style) {
            // Keep the transformed upper-left corner and the layer's own scale, rotation and flips.
            LayerTransform transform = draft.transform.value_or(layer->transform);
            const QPointF anchor = anchorOf(transform);
            const QSize was = textImageSize(*before), now = textImageSize(draft.style);
            const double scaleX = transform.size.width() / std::max(1, was.width());
            const double scaleY = transform.size.height() / std::max(1, was.height());
            transform.size = QSizeF(now.width() * scaleX, now.height() * scaleY);
            // Drawn at the scale it's shown, so a scaled text stays sharp.
            if (const QImage scaled = textImage(draft.style, QSizeF(scaleX, scaleY)); !scaled.isNull()) image = scaled;
            transform.origin += anchor - anchorOf(transform);
            const QUuid id = draft.layerID;
            finishOpacityEdit();
            edit(QStringLiteral("Edit Text"), [&](Document& doc) {
                Layer* target = doc.layer(id);
                target->image = image;
                target->transform = transform;
                setLayerText(*target, draft.style);
            });
        }
    } else {
        beginEdit(QStringLiteral("New Text Layer"));
        addPixelLayer(image, QPoint(int(std::lround(draft.origin.x())), int(std::lround(draft.origin.y()))), QStringLiteral("New Text Layer"), false);
        if (const Layer* made = activeLayer(); made && made->image.size() == image.size()) {
            const QUuid id = made->id;
            edit(QStringLiteral("New Text Layer"), [&](Document& doc) {
                Layer* layer = doc.layer(id);
                layer->name = textLayerName(draft.style.content);
                setLayerText(*layer, draft.style);
            });
        }
        endEdit();
    }
    textDefaults_ = draft.style;
    textDefaults_.colorRuns.clear();
    textDefaults_.fontRuns.clear();
    emit textChanged();
    emit canvasPreviewChanged();
    return true;
}

void EditorSession::cancelText() {
    if (!textDraft_) return;
    if (pickerText_) closeColorPicker(false);
    textDraft_.reset();
    emit textChanged();
    emit canvasPreviewChanged();
}

void EditorSession::editTextDraft(const TextStyle& style, int selectionStart, int selectionLength) {
    if (!textDraft_ || !style.isValid()) return;
    textDraft_->style = style;
    textDraft_->selectionStart = selectionStart;
    textDraft_->selectionLength = selectionLength;
    emit textDraftEdited();
}

void EditorSession::changeTextStyle(const std::function<void(TextStyle&, int, int)>& change) {
    if (!textDraft_ && activeLayer() && liveText(*activeLayer())) editActiveText();
    if (textDraft_) {
        TextStyle style = textDraft_->style;
        change(style, textDraft_->selectionStart, textDraft_->selectionLength);
        if (!style.isValid() || style == textDraft_->style) return;
        textDraft_->style = style;
    } else {
        TextStyle style = textDefaults_;
        change(style, 0, 0);
        if (!style.isValid()) return;
        textDefaults_ = style;
    }
    emit textChanged();
}

TextStyle EditorSession::currentTextStyle() const {
    if (textDraft_) return textDraft_->style;
    if (const Layer* layer = activeLayer())
        if (const auto style = liveText(*layer)) return *style;
    return textDefaults_;
}

QColor EditorSession::typeColor() const {
    if (colorPicker_ && pickerText_) return colorPicker_->color();
    if (textDraft_) {
        const TextDraft& d = *textDraft_;
        const int at = d.selectionLength > 0 ? d.selectionStart : std::max(0, d.selectionStart - 1);
        return d.style.content.isEmpty() ? d.style.color : d.style.colorAt(at);
    }
    return currentTextStyle().color;
}

void EditorSession::openTextColorPicker() {
    if (colorPicker_ || isMaskSelected()) return;
    colorPicker_ = std::make_unique<ColorPickerState>(false, typeColor());
    pickerText_ = true;
    emit colorPickerChanged();
}

QRectF EditorSession::textDraftRect() const {
    if (!textDraft_) return {};
    const QSizeF size = textBoxSize(textDraft_->style);
    if (!textDraft_->transform) return QRectF(textDraft_->origin, size);
    const double scale = textDraftScale();
    // Growing point text keeps its upper-left corner.
    return QRectF(textDraft_->transform->origin, size * scale);
}

void EditorSession::setTextBoxRect(const QRectF& rect) {
    if (!textDraft_ || !rect.isValid() || !std::isfinite(rect.x()) || !std::isfinite(rect.y())) return;
    const double scale = textDraftScale();
    const QSizeF box(std::max(16.0, std::round(rect.width() / scale)), std::max(16.0, std::round(rect.height() / scale)));
    if (box.width() > DocumentLimits::maxSide || box.height() > DocumentLimits::maxSide) return;
    textDraft_->style.boxSize = box;
    if (textDraft_->transform) textDraft_->transform->origin = rect.topLeft();
    else textDraft_->origin = rect.topLeft();
    emit textChanged();
}

double EditorSession::textDraftScale() const {
    if (!textDraft_ || !textDraft_->transform || !document_) return 1;
    const Layer* layer = document_->layer(textDraft_->layerID);
    const auto style = layer ? liveText(*layer) : std::nullopt;
    if (!style) return 1;
    return textDraft_->transform->size.width() / std::max(1, textImageSize(*style).width());
}

} // namespace pe
