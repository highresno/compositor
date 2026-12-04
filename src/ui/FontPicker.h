#pragma once

#include <QComboBox>
#include <QFrame>
#include <QPointer>
#include <QSet>

class QLineEdit;
class QListWidget;
class QToolButton;

namespace pe {

// The Type bar's font list (FontListPanel.swift): a search box that stays at the top, a line, and below it the faces,
// each set in its own face, scrolling on their own. Highlighting a face (pointer or arrow keys) previews it on the
// text; a click or Return chooses it, and Escape or a click elsewhere puts the text back.
class FontListPopup : public QFrame {
    Q_OBJECT
public:
    FontListPopup(const QStringList& names, const QString& selected, QWidget* parent);
    // Opens below `anchor`, or above it when there's no room below, with the face in use in the middle of the list.
    void open(QWidget* anchor);
    QLineEdit* field() const { return field_; }
    QListWidget* list() const { return list_; }
    // Closes the list once: `name` chosen, or empty for none.
    void dismiss(const QString& name);

signals:
    void highlighted(const QString& name);
    void finished(const QString& chosen);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void filter();
    void highlight(int row, bool scrolling);
    QStringList names_;
    QString selected_;
    QLineEdit* field_ = nullptr;
    QToolButton* clear_ = nullptr;
    QListWidget* list_ = nullptr;
    bool done_ = false;
};

// The closed control: the face in use, or "(Multiple)" for selected letters in more than one. A click opens the font
// list under it rather than a combo box's own list.
class FontPicker : public QComboBox {
    Q_OBJECT
public:
    explicit FontPicker(QWidget* parent);
    void setFontName(const QString& name); // Empty: several faces.
    QString fontName() const { return name_; }
    void showPopup() override;
    void hidePopup() override;
    FontListPopup* popup() const { return popup_; }

signals:
    void previewed(const QString& name); // The list trying a face on the text.
    void reverted();                     // Closed without one: the text as it was.
    void chosen(const QString& name);

private:
    QString name_;
    QPointer<FontListPopup> popup_;
    qint64 closedAt_ = 0;
    // Faces the text has used: kept listed even when the system list leaves them out.
    QSet<QString> inUse_;
};

} // namespace pe
