#pragma once

#include <QWidget>

class QLabel;

namespace pe {

// The bar along the bottom: zoom, canvas size and color mode on the left, the tool's help line on the right
// (ContentView.swift, statusBar).
class StatusBar : public QWidget {
    Q_OBJECT
public:
    explicit StatusBar(QWidget* parent = nullptr);

    void setDocumentInfo(const QString& zoom, const QString& size); // Empty: no document open.
    void setHint(const QString& hint);
    void setMeasure(const QString& text); // A selection's or shape's size; empty hides it.
    QString measure() const;

private:
    QLabel* zoom_ = nullptr;
    QLabel* size_ = nullptr;
    QLabel* mode_ = nullptr;
    QLabel* measure_ = nullptr;
    QLabel* hint_ = nullptr;
};

} // namespace pe
