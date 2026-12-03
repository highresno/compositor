#pragma once

#include "theme/Tokens.h"

#include <QFont>
#include <QObject>

class QApplication;

namespace pe {

enum class FontRole { Title, Control, ControlStrong, Small, Caption, LayerName };

// The active theme: tokens for the current mode, applied to the application as a palette and a style sheet.
// Widgets that paint themselves read colors and sizes from here and repaint on changed().
class Theme : public QObject {
    Q_OBJECT
public:
    static Theme& instance();

    void apply(QApplication& app, ThemeMode mode);
    ThemeMode mode() const { return mode_; }
    const Tokens& tokens() const { return tokens_; }

    static QColor color(const QString& key) { return instance().tokens_.color(key); }
    static int size(const QString& key) { return instance().tokens_.size(key); }
    static QFont font(FontRole role);

signals:
    void changed();

private:
    Theme() = default;
    QString styleSheet() const;

    Tokens tokens_;
    ThemeMode mode_ = ThemeMode::Dark;
};

} // namespace pe
