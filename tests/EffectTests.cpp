// Layer effects: the manifest's "effects" object, the renderer, the canvas and the session's commands.

#include "document/EditorSession.h"
#include "document/Flatten.h"
#include "document/LayerEffects.h"
#include "document/ProjectStore.h"

#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

namespace {

QImage square(int side, QColor color, int pad = 0) {
    QImage image(side + pad * 2, side + pad * 2, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.fillRect(QRect(pad, pad, side, side), color);
    return image;
}

QColor at(const QImage& image, int x, int y) { return QColor::fromRgba(qUnpremultiply(image.pixel(x, y))); }

QUuid addPixels(EditorSession& session, const QRectF& rect, QColor color) {
    session.addBlankLayer();
    const QUuid id = session.activeLayer()->id;
    session.edit("Paint", [&](Document& doc) {
        Layer* layer = doc.layer(id);
        layer->image = QImage(int(rect.width()), int(rect.height()), QImage::Format_ARGB32_Premultiplied);
        layer->image.fill(color);
        layer->transform.origin = rect.topLeft();
        layer->transform.size = rect.size();
    });
    return id;
}

} // namespace

class EffectTests : public QObject {
    Q_OBJECT
private slots:
    void manifestKeysMatchTheOriginal() {
        // As the original writes them: every field, colors 0–1; a missing "enabled" (older projects) means shown.
        const QJsonObject json = QJsonDocument::fromJson(R"({
            "stroke": {"size": 6, "red": 1, "green": 0, "blue": 0, "opacity": 0.5, "inside": true},
            "shadow": {"enabled": false, "angle": 120, "distance": 8, "blur": 4, "red": 0, "green": 0, "blue": 0, "opacity": 0.75},
            "outerGlow": {"enabled": true, "size": 12, "red": 1, "green": 1, "blue": 0.5, "opacity": 0.6}
        })").object();
        const auto effects = LayerEffects::fromJson(json);
        QVERIFY(effects);
        QVERIFY(effects->stroke && effects->stroke->enabled && effects->stroke->inside);
        QCOMPARE(effects->stroke->size, 6.0);
        QVERIFY(effects->shadow && !effects->shadow->enabled);
        QCOMPARE(effects->shadow->angle, 120.0);
        QCOMPARE(effects->kinds(), (QList<LayerEffectKind>{LayerEffectKind::Stroke, LayerEffectKind::Shadow, LayerEffectKind::OuterGlow}));
        QCOMPARE(effects->visible().kinds(), (QList<LayerEffectKind>{LayerEffectKind::Stroke, LayerEffectKind::OuterGlow}));
        QCOMPARE(LayerEffects::fromJson(effects->toJson()), effects);
        const QJsonObject stroke = effects->toJson().value("stroke").toObject();
        for (const char* key : {"enabled", "size", "red", "green", "blue", "opacity", "inside"}) QVERIFY2(stroke.contains(key), key);
        // Out of range is refused as a whole.
        QJsonObject broken = json;
        broken.insert("stroke", QJsonObject{{"size", 900}, {"red", 0}, {"green", 0}, {"blue", 0}, {"opacity", 1}, {"inside", false}});
        QVERIFY(!LayerEffects::fromJson(broken));
        // Shadows fall away from the light: 90° drops them straight down.
        ShadowEffect shadow;
        shadow.distance = 10;
        QVERIFY(std::abs(shadow.offset().x()) < 1e-9 && std::abs(shadow.offset().y() - 10) < 1e-9);
        shadow.angle = 0;
        QVERIFY(std::abs(shadow.offset().x() + 10) < 1e-9);
    }

    void effectsSaveAndOpenWithTheLayer() {
        QTemporaryDir dir;
        Document doc;
        doc.width = doc.height = 8;
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = "Styled";
        layer.image = square(8, Qt::red);
        layer.transform.size = QSizeF(8, 8);
        LayerEffects effects;
        effects.add(LayerEffectKind::Stroke, Qt::blue);
        effects.add(LayerEffectKind::InnerGlow, Qt::white);
        setLayerEffects(layer, effects);
        doc.layers = {layer};
        doc.activeLayerID = layer.id;
        const QString path = dir.filePath("Effects.comp");
        QCOMPARE(ProjectStore::save(doc, path), QString());
        const auto loaded = ProjectStore::load(path);
        QVERIFY2(loaded.document, qPrintable(loaded.error));
        QCOMPARE(layerEffects(loaded.document->layers.first()), effects);
    }

    void strokeOutsideAndInside() {
        const QImage image = square(20, Qt::white);
        LayerEffects effects;
        effects.add(LayerEffectKind::Stroke, Qt::red);
        effects.stroke->size = 4;
        const auto outside = LayerEffectsRenderer::render(image, {}, effects);
        QVERIFY(!outside.image.isNull());
        QCOMPARE(outside.inset, 6);
        QCOMPARE(outside.image.size(), QSize(32, 32));
        const int i = outside.inset;
        QCOMPARE(at(outside.image, i - 2, i + 10), QColor(Qt::red));        // Beside the left edge.
        QCOMPARE(at(outside.image, i + 10, i + 10), QColor(Qt::white));     // The layer on top.
        QCOMPARE(qAlpha(outside.image.pixel(i - 6, i + 10)), 0);           // Past the stroke.
        // Round at the corners: a pixel diagonally 4 out is beyond the reach.
        QVERIFY(qAlpha(outside.image.pixel(i - 4, i - 4)) < 64);
        effects.stroke->inside = true;
        const auto inside = LayerEffectsRenderer::render(image, {}, effects);
        QCOMPARE(inside.inset, 2);
        QCOMPARE(at(inside.image, inside.inset + 1, inside.inset + 10), QColor(Qt::red));
        QCOMPARE(at(inside.image, inside.inset + 10, inside.inset + 10), QColor(Qt::white));
        QCOMPARE(qAlpha(inside.image.pixel(0, 10)), 0);
    }

    void dropShadowFallsAwayFromTheLight() {
        const QImage image = square(20, Qt::white);
        LayerEffects effects;
        effects.add(LayerEffectKind::Shadow, Qt::black);
        effects.shadow->blur = 0;
        effects.shadow->distance = 10;
        effects.shadow->opacity = 1;
        const auto rendered = LayerEffectsRenderer::render(image, {}, effects);
        const int i = rendered.inset;
        QCOMPARE(i, 12);
        QCOMPARE(at(rendered.image, i + 10, i + 25), QColor(Qt::black)); // Below the layer.
        QCOMPARE(qAlpha(rendered.image.pixel(i + 10, i - 5)), 0);         // Not above it.
        QCOMPARE(at(rendered.image, i + 10, i + 10), QColor(Qt::white));  // Behind the layer.
        // Blurred, it softens across its edge.
        effects.shadow->blur = 10;
        const auto soft = LayerEffectsRenderer::render(image, {}, effects);
        const int s = soft.inset;
        const int edge = qAlpha(soft.image.pixel(s + 10, s + 30));
        QVERIFY2(edge > 60 && edge < 200, qPrintable(QString::number(edge)));
    }

    void overlayAndInnerEffectsKeepTheLayersAlpha() {
        QImage image = square(20, QColor(255, 255, 255, 128));
        LayerEffects effects;
        effects.add(LayerEffectKind::ColorOverlay, QColor(0, 0, 255));
        auto rendered = LayerEffectsRenderer::render(image, {}, effects);
        const QColor overlaid = at(rendered.image, rendered.inset + 10, rendered.inset + 10);
        QCOMPARE(overlaid.alpha(), 128);
        QVERIFY(overlaid.blue() > 250 && overlaid.red() < 5);
        // Inner glow: strongest at the edge, fading inward.
        image = square(40, Qt::black);
        effects = LayerEffects{};
        effects.add(LayerEffectKind::InnerGlow, Qt::white);
        effects.innerGlow->opacity = 1;
        rendered = LayerEffectsRenderer::render(image, {}, effects);
        const int i = rendered.inset;
        QVERIFY(qGray(rendered.image.pixel(i, i + 20)) > qGray(rendered.image.pixel(i + 20, i + 20)) + 60);
        QCOMPARE(qAlpha(rendered.image.pixel(i - 1, i + 20)), 0);
        // Inner shadow: cast inside along the edge the light comes from.
        image = square(40, Qt::white);
        effects = LayerEffects{};
        effects.add(LayerEffectKind::InnerShadow, Qt::black);
        effects.innerShadow->opacity = 1;
        effects.innerShadow->blur = 0;
        rendered = LayerEffectsRenderer::render(image, {}, effects);
        const int j = rendered.inset;
        QCOMPARE(at(rendered.image, j + 20, j + 3), QColor(Qt::black)); // Under the top edge.
        QCOMPARE(at(rendered.image, j + 20, j + 36), QColor(Qt::white)); // Not along the bottom.
    }

    void outerGlowSurroundsTheShape() {
        const QImage image = square(20, Qt::black);
        LayerEffects effects;
        effects.add(LayerEffectKind::OuterGlow, Qt::white);
        effects.outerGlow->size = 6;
        const auto rendered = LayerEffectsRenderer::render(image, {}, effects);
        const int i = rendered.inset;
        QCOMPARE(i, 20);
        const int near = qAlpha(rendered.image.pixel(i - 1, i + 10)), far = qAlpha(rendered.image.pixel(1, 1));
        QVERIFY2(near > 50, qPrintable(QString::number(near)));
        QCOMPARE(far, 0);
        QCOMPARE(at(rendered.image, i + 10, i + 10), QColor(Qt::black));
    }

    void maskShapesTheEffects() {
        // Only the left half shows through the mask, so the stroke follows that half.
        const QImage image = square(20, Qt::white);
        QImage mask(20, 20, QImage::Format_Grayscale8);
        mask.fill(0);
        QPainter(&mask).fillRect(QRect(0, 0, 10, 20), Qt::white);
        LayerEffects effects;
        effects.add(LayerEffectKind::Stroke, Qt::red);
        effects.stroke->size = 2;
        const auto rendered = LayerEffectsRenderer::render(image, mask, effects);
        const int i = rendered.inset;
        QCOMPARE(at(rendered.image, i + 11, i + 10), QColor(Qt::red));
        QCOMPARE(qAlpha(rendered.image.pixel(i + 15, i + 10)), 0);
    }

    void theCanvasShowsEffects() {
        EditorSession session;
        session.newDocument(60, 60, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(20, 20, 20, 20), Qt::black);
        session.addEffect(LayerEffectKind::Stroke);
        QCOMPARE(session.history().undoLabel(), QString("Add Stroke"));
        QVERIFY(session.effectsEditing() == (EditorSession::EffectRef{id, LayerEffectKind::Stroke}));
        session.changeEffects([](LayerEffects& e) {
            e.stroke->size = 3;
            e.stroke->red = 1, e.stroke->green = 0, e.stroke->blue = 0;
        });
        QCOMPARE(session.history().undoLabel(), QString("Edit Stroke"));
        QImage shown = flattenDocument(session.displayDocument());
        QCOMPARE(QColor(shown.pixel(18, 30)), QColor(Qt::red));
        QCOMPARE(QColor(shown.pixel(30, 30)), QColor(Qt::black));
        QCOMPARE(QColor(shown.pixel(10, 30)), QColor(Qt::white));
        session.finishEffectsEditing(true);
        // Hidden, it goes; shown again, it comes back.
        session.toggleEffect(LayerEffectKind::Stroke, id);
        QCOMPARE(session.history().undoLabel(), QString("Hide Stroke"));
        QCOMPARE(QColor(flattenDocument(session.displayDocument()).pixel(18, 30)), QColor(Qt::white));
        session.toggleEffect(LayerEffectKind::Stroke, id);
        // A moved and scaled layer carries its effects with it.
        session.edit("Move", [&](Document& doc) {
            doc.layer(id)->transform.origin = QPointF(10, 10);
            doc.layer(id)->transform.size = QSizeF(40, 40);
        });
        shown = flattenDocument(session.displayDocument());
        QCOMPARE(QColor(shown.pixel(6, 30)), QColor(Qt::red)); // 3 px at twice the size, outside x = 10.
        QCOMPARE(QColor(shown.pixel(2, 30)), QColor(Qt::white));
    }

    void cancelPutsBackOnlyThisEffect() {
        EditorSession session;
        session.newDocument(40, 40, 72, QColor(Qt::white));
        const QUuid id = addPixels(session, QRectF(10, 10, 20, 20), Qt::black);
        session.addEffect(LayerEffectKind::Shadow);
        session.finishEffectsEditing(true);
        // A new effect cancelled goes again.
        session.addEffect(LayerEffectKind::OuterGlow);
        QVERIFY(session.activeEffects().outerGlow);
        session.finishEffectsEditing(false);
        QVERIFY(!session.activeEffects().outerGlow);
        QVERIFY(session.activeEffects().shadow);
        // An edit cancelled goes back to what it was.
        session.selectEffect(LayerEffectKind::Shadow, id, true);
        session.changeEffects([](LayerEffects& e) { e.shadow->distance = 40; });
        session.finishEffectsEditing(false);
        QCOMPARE(session.activeEffects().shadow->distance, 20.0);
        // Selected, it can be removed.
        session.selectEffect(LayerEffectKind::Shadow, id);
        QVERIFY(session.selectedEffect());
        session.removeSelectedEffect();
        QCOMPARE(session.history().undoLabel(), QString("Remove Drop Shadow"));
        QVERIFY(session.activeEffects().isEmpty());
        QVERIFY(!session.document()->layer(id)->extra.contains("effects"));
    }

    void copyAnEffectToAnotherLayer() {
        EditorSession session;
        session.newDocument(40, 40, 72, QColor(Qt::white));
        const QUuid first = addPixels(session, QRectF(0, 0, 10, 10), Qt::black);
        session.addEffect(LayerEffectKind::Stroke);
        session.changeEffects([](LayerEffects& e) { e.stroke->size = 7; });
        session.finishEffectsEditing(true);
        const QUuid second = addPixels(session, QRectF(20, 20, 10, 10), Qt::black);
        QVERIFY(session.canCopyEffect(LayerEffectKind::Stroke, first, second));
        QVERIFY(!session.canCopyEffect(LayerEffectKind::Shadow, first, second));
        session.copyEffect(LayerEffectKind::Stroke, first, second);
        QCOMPARE(session.history().undoLabel(), QString("Copy Stroke"));
        QCOMPARE(layerEffects(*session.document()->layer(second)).stroke->size, 7.0);
        // Folders and blank layers take none.
        session.addGroup();
        QVERIFY(!session.canEditEffects());
    }

    void theColorPickerPreviewsAnEffectsColor() {
        EditorSession session;
        session.newDocument(40, 40, 72, QColor(Qt::white));
        addPixels(session, QRectF(10, 10, 20, 20), Qt::black);
        session.addEffect(LayerEffectKind::ColorOverlay);
        session.openEffectColorPicker(LayerEffectKind::ColorOverlay);
        QVERIFY(session.colorPicker());
        session.sampleIntoColorPicker(QColor(0, 200, 0));
        QCOMPARE(QColor(flattenDocument(session.displayDocument()).pixel(20, 20)), QColor(0, 200, 0));
        // Not stored until OK.
        QCOMPARE(session.activeEffects().colorOverlay->red, 1.0); // Still the background color it started with.
        session.closeColorPicker(true);
        QVERIFY(std::abs(session.activeEffects().colorOverlay->green - 200 / 255.0) < 1e-6);
        session.finishEffectsEditing(true);
        QCOMPARE(QColor(flattenDocument(session.displayDocument()).pixel(20, 20)), QColor(0, 200, 0));
    }
};

QTEST_GUILESS_MAIN(EffectTests)
#include "EffectTests.moc"
