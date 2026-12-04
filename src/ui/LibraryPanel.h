#pragma once

#include <QWidget>

class QLabel;
class QListWidget;
class QToolButton;

namespace pe {

class EditorSession;
class SwatchGrid;

// The Vector workspace's library (Illustrator's Swatches and Symbols panels together), under Appearance.
// Swatches: the document's named colors; click puts one on the selected path's fill, Alt-click on its stroke (with
// no path selected, the foreground or background color); a white corner marks a global color, whose paths change
// with it. Symbols: each symbol with its number of instances; Create makes one of the selected layers, Place adds
// another instance, Detach turns the selected one back into a plain folder.
class LibraryPanel : public QWidget {
    Q_OBJECT
public:
    explicit LibraryPanel(EditorSession* session, QWidget* parent = nullptr);
    void sync();

private:
    void swatchMenu(const QString& id, const QPoint& globalPos);
    QString currentSymbol() const;
    void setSectionOpen(QToolButton* title, bool open);

    EditorSession* session_;
    SwatchGrid* grid_ = nullptr;
    QToolButton *addSwatch_ = nullptr, *addGlobal_ = nullptr;
    QListWidget* symbols_ = nullptr;
    QToolButton *swatchesTitle_ = nullptr, *symbolsTitle_ = nullptr;
    int symbolCount_ = -1; // Symbols at the last sync; -1 before the first.
    QWidget *swatchesBody_ = nullptr, *symbolsBody_ = nullptr;
    QToolButton *createSymbol_ = nullptr, *placeSymbol_ = nullptr, *detachSymbol_ = nullptr;
};

} // namespace pe
