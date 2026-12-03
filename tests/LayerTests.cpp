// The Layers panel's actions on the session: what each one does to the stack, and that each is one undo step.

#include "document/EditorSession.h"

#include <QtTest>

using namespace pe;

namespace {

QStringList names(const EditorSession& session) {
    QStringList result;
    for (const Layer& layer : session.document()->layers) result.append(layer.name);
    return result;
}

QStringList listed(const EditorSession& session) {
    QStringList result;
    for (const LayerEntry& entry : layerEntries(*session.document(), true, session.collapsedGroups()))
        result.append(QString(entry.depth * 2, QLatin1Char(' ')) + session.document()->layers[entry.index].name);
    return result;
}

QUuid idOf(const EditorSession& session, const QString& name) {
    for (const Layer& layer : session.document()->layers)
        if (layer.name == name) return layer.id;
    return {};
}

} // namespace

class LayerTests : public QObject {
    Q_OBJECT
private slots:
    void newLayersGoAboveTheActiveOne() {
        EditorSession session;
        session.newDocument(100, 80, 72, QColor(Qt::white));
        session.addBlankLayer();
        session.addBlankLayer();
        QCOMPARE(names(session), (QStringList{"Background", "Layer 1", "Layer 2"}));
        session.setActiveLayer(idOf(session, "Background"));
        session.addBlankLayer();
        QCOMPARE(names(session), (QStringList{"Background", "Layer 3", "Layer 1", "Layer 2"}));
        QCOMPARE(session.activeLayer()->name, QString("Layer 3"));
        QCOMPARE(session.activeLayer()->transform.size, QSizeF(100, 80));
        QCOMPARE(session.history().undoLabel(), QString("New Blank Layer"));
        session.undo();
        QCOMPARE(names(session), (QStringList{"Background", "Layer 1", "Layer 2"}));
    }

    void foldersTakeNewLayersAndListThemIndented() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addGroup();
        QCOMPARE(session.activeLayer()->name, QString("Folder 1"));
        session.addBlankLayer();
        session.addBlankLayer();
        QCOMPARE(session.activeLayer()->parentID, idOf(session, "Folder 1"));
        QCOMPARE(listed(session), (QStringList{"Folder 1", "  Layer 2", "  Layer 1", "Background"}));
        session.toggleGroupExpansion(idOf(session, "Folder 1"));
        QCOMPARE(listed(session), (QStringList{"Folder 1", "Background"}));
        // Closing the folder that holds the active layer makes the folder active.
        QCOMPARE(session.activeLayer()->name, QString("Folder 1"));
    }

    void deletingAFolderTakesItsContents() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addGroup();
        session.addBlankLayer();
        session.setActiveLayer(idOf(session, "Folder 1"));
        session.deleteActiveLayer();
        QCOMPARE(names(session), (QStringList{"Background"}));
        QCOMPARE(session.activeLayer()->name, QString("Background"));
        session.undo();
        QCOMPARE(listed(session), (QStringList{"Folder 1", "  Layer 1", "Background"}));
    }

    void deletingABaseReleasesItsClippedLayers() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addBlankLayer();
        session.addBlankLayer();
        session.edit("Clip", [&](Document& doc) { doc.layers[2].maskSourceID = doc.layers[1].id; });
        session.deleteLayer(idOf(session, "Layer 1"));
        QVERIFY(session.document()->layer(idOf(session, "Layer 2"))->maskSourceID.isNull());
    }

    void anOpacityDragIsOneStep() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        const int before = session.history().position();
        session.beginOpacityEdit();
        for (double value : {0.9, 0.7, 0.5}) session.setLayerOpacity(value);
        session.finishOpacityEdit();
        QCOMPARE(session.activeLayer()->opacity, 0.5);
        QCOMPARE(session.history().undoLabel(), QString("Layer Opacity"));
        session.undo();
        QCOMPARE(session.activeLayer()->opacity, 1.0);
        QCOMPARE(session.history().position(), before);
        // A press that changes nothing records nothing.
        session.beginOpacityEdit();
        session.finishOpacityEdit();
        QVERIFY(!session.history().canUndo());
        session.setLayerOpacity(1.7);
        QCOMPARE(session.activeLayer()->opacity, 1.0);
    }

    void choosingALayerIsNotAStep() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addBlankLayer();
        const int position = session.history().position();
        session.setActiveLayer(idOf(session, "Background"));
        QCOMPARE(session.history().position(), position);
    }

    void eyeSwipesAreOneStep() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addBlankLayer();
        session.addBlankLayer();
        const auto visible = session.beginVisibilitySwipe(idOf(session, "Layer 2"));
        QCOMPARE(visible, std::optional<bool>(false));
        session.setVisibilityInSwipe(idOf(session, "Layer 1"), false);
        session.endVisibilitySwipe();
        QVERIFY(!session.document()->layer(idOf(session, "Layer 1"))->visible);
        QCOMPARE(session.history().undoLabel(), QString("Hide Layer"));
        session.undo();
        QVERIFY(session.document()->layer(idOf(session, "Layer 1"))->visible);
        QVERIFY(session.document()->layer(idOf(session, "Layer 2"))->visible);
    }

    void aHiddenBaseShowsItsWholeStack() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addBlankLayer();
        session.addBlankLayer();
        session.edit("Clip", [&](Document& doc) {
            doc.layers[2].maskSourceID = doc.layers[1].id;
            doc.layers[1].visible = false;
        });
        const auto entries = layerEntries(*session.document(), true);
        QVERIFY(!entries[0].visible); // Layer 2, clipped to a hidden base.
        session.toggleLayerVisibility(idOf(session, "Layer 2"));
        QVERIFY(session.document()->layer(idOf(session, "Layer 1"))->visible);
        QCOMPARE(session.history().undoLabel(), QString("Show Layers"));
    }

    void blendPreviewOnlyChangesWhatTheCanvasShows() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.previewBlendMode(BlendMode::Multiply);
        QCOMPARE(session.displayDocument().layers[0].blendMode, BlendMode::Multiply);
        QCOMPARE(session.activeLayer()->blendMode, BlendMode::Normal);
        QVERIFY(!session.history().canUndo());
        session.setLayerBlendMode(BlendMode::Screen);
        QCOMPARE(session.activeLayer()->blendMode, BlendMode::Screen);
        QCOMPARE(session.displayDocument().layers[0].blendMode, BlendMode::Screen);
        QCOMPARE(session.history().undoLabel(), QString("Layer Blend Mode"));
        session.addGroup();
        QVERIFY(!session.canEditAppearance()); // Folders keep Normal.
        QVERIFY(session.canEditOpacity());
    }

    void placingLayersInAndOutOfFolders() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addBlankLayer();             // Layer 1
        session.addGroup();                  // Folder 1
        const QUuid folder = idOf(session, "Folder 1");
        const QUuid layer1 = idOf(session, "Layer 1");
        QVERIFY(session.placeLayer(layer1, folder));
        QCOMPARE(listed(session), (QStringList{"Folder 1", "  Layer 1", "Background"}));
        QCOMPARE(session.history().undoLabel(), QString("Move Layer"));
        // A folder can't go inside itself.
        QVERIFY(!session.canPlaceLayer(folder, folder));
        // Out again, to the bottom.
        QVERIFY(session.placeLayer(layer1, QUuid(), QUuid(), true));
        QCOMPARE(listed(session), (QStringList{"Folder 1", "Background", "Layer 1"}));
        // A folder moves with its contents.
        session.placeLayer(layer1, folder);
        QVERIFY(session.placeLayer(folder, QUuid(), QUuid(), true));
        QCOMPARE(listed(session), (QStringList{"Background", "Folder 1", "  Layer 1"}));
        QCOMPARE(names(session), (QStringList{"Layer 1", "Folder 1", "Background"}));
        // Where it already is: nothing to do, no step.
        QVERIFY(!session.placeLayer(idOf(session, "Background"), QUuid(), folder));
        QVERIFY(session.placeLayer(idOf(session, "Background"), QUuid(), QUuid(), true));
        QCOMPARE(names(session), (QStringList{"Background", "Layer 1", "Folder 1"}));
        // Above a folder means above its contents too.
        QVERIFY(session.placeLayer(idOf(session, "Background"), QUuid(), folder));
        QCOMPARE(names(session), (QStringList{"Layer 1", "Folder 1", "Background"}));
    }

    void movingAClippedLayerAwayReleasesIt() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addBlankLayer();
        session.addBlankLayer();
        session.edit("Clip", [&](Document& doc) { doc.layers[2].maskSourceID = doc.layers[1].id; });
        session.placeLayer(idOf(session, "Layer 2"), QUuid(), QUuid(), true);
        QVERIFY(session.document()->layer(idOf(session, "Layer 2"))->maskSourceID.isNull());
        // A layer put between a base and its clipped layer joins the group.
        session.undo();
        session.setActiveLayer(idOf(session, "Layer 1"));
        session.addBlankLayer();
        QCOMPARE(session.activeLayer()->maskSourceID, idOf(session, "Layer 1"));
    }

    void movedAndGroupedLayersSaveAndOpen() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.addBlankLayer();
        session.addBlankLayer();
        session.selectLayers({idOf(session, "Layer 1"), idOf(session, "Layer 2")}, idOf(session, "Layer 2"));
        session.groupSelectedLayers();
        QCOMPARE(listed(session), (QStringList{"Folder 1", "  Layer 2", "  Layer 1", "Background"}));
        QVERIFY(session.placeLayer(idOf(session, "Folder 1"), QUuid(), QUuid(), true));
        QTemporaryDir dir;
        const QString path = dir.filePath("Moved.comp");
        QCOMPARE(session.save(path), QString());
        EditorSession reopened;
        QCOMPARE(reopened.open(path), QString());
        QCOMPARE(listed(reopened), listed(session));
        reopened.setActiveLayer(idOf(reopened, "Folder 1"));
        reopened.ungroupLayers();
        QCOMPARE(listed(reopened), (QStringList{"Background", "Layer 2", "Layer 1"}));
        QCOMPARE(reopened.selectedLayerIDs().size(), 2);
    }

    void renaming() {
        EditorSession session;
        session.newDocument(10, 10, 72, QColor(Qt::white));
        session.renameLayer(idOf(session, "Background"), "  Paper  ");
        QCOMPARE(names(session), (QStringList{"Paper"}));
        session.renameLayer(idOf(session, "Paper"), "   ");
        QCOMPARE(names(session), (QStringList{"Paper"}));
        QCOMPARE(session.history().undoLabel(), QString("Rename Layer"));
    }
};

QTEST_GUILESS_MAIN(LayerTests)
#include "LayerTests.moc"
