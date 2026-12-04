#pragma once

#include <QPointer>
#include <QWidget>

namespace pe {

class EditorSession;

// At the foot of the canvas, a pill for each way it's showing the document other than as it is (ContentView.swift,
// ProofBadge, MaskAloneBadge, CanvasPillView): CMYK Proof and CMYK Gamut Warning naming the profile, and Layer Mask
// naming the layer whose mask shows alone; each with a button that leaves it.
class CanvasPills : public QWidget {
    Q_OBJECT
public:
    explicit CanvasPills(QWidget* parent = nullptr);
    void setSession(EditorSession* session);
    // The pills showing, by title, top to bottom; for tests.
    QStringList titles() const;

private:
    void rebuild();
    QWidget* pill(int icon, const QString& title, const QString& detail, const QString& closeHelp, std::function<void()> close);

    QPointer<EditorSession> session_;
    QMetaObject::Connection options_, document_;
};

} // namespace pe
