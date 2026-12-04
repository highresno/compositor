#include "document/EditorSession.h"
#include "document/LightEffects.h"
#include "ml/Models.h"
#include "ui/ModelDownloads.h"

#include <QPainter>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace pe;

// The subject and depth models run by ONNX Runtime (src/ml), with two tiny stand-ins (tests/data/make_test_models.py)
// in place of BiRefNet and Depth Anything: the plumbing, not the models' judgment.
class ModelTests : public QObject {
    Q_OBJECT
    QTemporaryDir folder_;

    static QString data(const QString& name) { return QStringLiteral(PE_TEST_DATA "/") + name; }

    // Dark on the left, bright on the right.
    static QImage halves(QSize size = QSize(120, 80)) {
        QImage image(size, QImage::Format_RGBA8888_Premultiplied);
        image.fill(QColor(10, 10, 10));
        QPainter painter(&image);
        painter.fillRect(QRect(size.width() / 2, 0, size.width() / 2, size.height()), QColor(240, 240, 240));
        return image;
    }

private slots:
    void initTestCase() {
        if (!ml::isAvailable()) QSKIP("Built without ONNX Runtime");
        QVERIFY(folder_.isValid());
        ml::setModelDirectory(folder_.path());
    }

    void notInstalledIsNothing() {
        QVERIFY(!ml::isInstalled(ml::Model::Subject));
        QVERIFY(ml::run(ml::Model::Subject, halves()).isNull());
        ml::install();
        QVERIFY(!SubjectFinder::hasSubjectModel());
        // An opaque photo has no subject without it.
        QVERIFY(SubjectFinder::subject(halves()).isNull());
    }

    void downloadsIntoTheModelsFolder() {
        ModelDownloads downloads;
        ml::setDownloadUrl(ml::Model::Subject, QUrl::fromLocalFile(data(QStringLiteral("subject_test.onnx"))));
        ml::setDownloadUrl(ml::Model::Depth, QUrl::fromLocalFile(data(QStringLiteral("depth_test.onnx"))));
        QSignalSpy finished(&downloads, &ModelDownloads::finished);
        downloads.ensure(ml::Model::Subject);
        downloads.ensure(ml::Model::Depth);
        QTRY_COMPARE(finished.count(), 2);
        for (const auto& arguments : finished) QCOMPARE(arguments.at(1).toString(), QString());
        QVERIFY(ml::isInstalled(ml::Model::Subject));
        QVERIFY(ml::isInstalled(ml::Model::Depth));
        // Here already: nothing more to fetch.
        downloads.ensure(ml::Model::Subject);
        QVERIFY(!downloads.isDownloading(ml::Model::Subject));
    }

    void modelsAnswerAtThePicturesSize() {
        const QImage picture = halves();
        const QImage subject = ml::run(ml::Model::Subject, picture);
        QCOMPARE(subject.size(), picture.size());
        QCOMPARE(subject.format(), QImage::Format_Grayscale8);
        QVERIFY(qGray(subject.pixel(110, 40)) > 200); // Bright: the stand-in's subject.
        QVERIFY(qGray(subject.pixel(10, 40)) < 60);
        const QImage depth = ml::run(ml::Model::Depth, picture);
        QCOMPARE(depth.size(), picture.size());
        QVERIFY(qGray(depth.pixel(110, 40)) > qGray(depth.pixel(10, 40))); // Bright is near for the stand-in.
        // Through SubjectFinder, as the filters ask.
        QVERIFY(SubjectFinder::hasSubjectModel());
        QVERIFY(!SubjectFinder::subject(picture).isNull());
        QVERIFY(!SubjectFinder::depth(picture).isNull());
    }

    void rimLightFindsTheSubjectOffTheMainThread() {
        EditorSession session;
        session.newDocument(120, 80, 72, QColor(Qt::white));
        session.addBlankLayer();
        const QUuid id = session.activeLayer()->id;
        session.edit("Photo", [&](Document& doc) {
            Layer* layer = doc.layer(id);
            layer->image = halves();
            layer->transform.size = QSizeF(120, 80);
        });
        QVERIFY(session.beginAdjustment(AdjustmentKind::RimLight));
        QVERIFY(session.adjustmentEdit()->finding);
        QTRY_VERIFY(!session.adjustmentEdit()->finding);
        QVERIFY(!session.adjustmentEdit()->subject.isNull());
        QVERIFY(!session.adjustmentEdit()->failed);
        session.commitAdjustment();
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Rim Light"));
        // OK straight away waits for the model's answer.
        QVERIFY(session.beginAdjustment(AdjustmentKind::VolumetricLight));
        session.commitAdjustment();
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Volumetric Light"));        // Extract Depth: once the depth is in, the filter closes and the depth comes in as a layer above, near white.
        QVERIFY(session.beginAdjustment(AdjustmentKind::VolumetricLight));
        QVERIFY(!session.canExtractDepth());
        QTRY_VERIFY(session.canExtractDepth());
        QVERIFY(session.extractDepth());
        QVERIFY(!session.adjustmentEdit());
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Extract Depth"));
        const Layer* depth = session.activeLayer();
        QCOMPARE(depth->name, QStringLiteral("Depth"));
        QCOMPARE(session.document()->indexOf(depth->id), session.document()->indexOf(id) + 1);
        QCOMPARE(depth->image.size(), QSize(120, 80));
        QVERIFY(qGray(depth->image.pixel(110, 40)) > qGray(depth->image.pixel(10, 40)));
        QCOMPARE(qAlpha(depth->image.pixel(10, 40)), 255);
    }

    void removeBackgroundFindsTheSubjectOfAPhoto() {
        EditorSession session;
        session.newDocument(120, 80, 72, QColor(Qt::white));
        session.addBlankLayer();
        const QUuid id = session.activeLayer()->id;
        session.edit("Photo", [&](Document& doc) {
            Layer* layer = doc.layer(id);
            layer->image = halves();
            layer->transform.size = QSizeF(120, 80);
        });
        // An opaque photo: only the model can tell its subject.
        QVERIFY(session.beginAdjustment(AdjustmentKind::RemoveBackground));
        QVERIFY(session.adjustmentEdit()->finding);
        session.commitAdjustment();
        QCOMPARE(session.history().undoLabel(), QStringLiteral("Remove Background"));
        const Layer* layer = session.document()->layer(id);
        QVERIFY(layer->mask);
        QVERIFY(qGray(layer->mask->pixels.pixel(110, 40)) > qGray(layer->mask->pixels.pixel(10, 40)));
    }

    void selectSubjectOutlinesWhatTheModelFinds() {
        EditorSession session;
        session.newDocument(120, 80, 72, QColor(Qt::white));
        session.edit("Photo", [&](Document& doc) { doc.layers.front().image = halves(); });
        QSignalSpy done(&session, &EditorSession::subjectSelected);
        session.selectSubject();
        QVERIFY(!session.canSelectSubject()); // Once at a time.
        QTRY_COMPARE(done.count(), 1);
        QVERIFY(session.selection());
        QCOMPARE(session.selection()->path.boundingRect(), QRectF(60, 0, 60, 80)); // The bright half, the stand-in's subject.
    }

    void cleanupTestCase() {
        SubjectFinder::setSubjectFinder({});
        SubjectFinder::setDepthFinder({});
    }
};

QTEST_MAIN(ModelTests)
#include "ModelTests.moc"
