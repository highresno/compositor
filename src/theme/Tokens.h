#pragma once

#include <QColor>
#include <QHash>
#include <QString>
#include <QVariant>

namespace pe {

enum class ThemeMode { Dark, Light };

// Design tokens loaded from tokens.json: colors per theme (with {primitive} references resolved), sizes and fonts.
// Keys are the dotted names in the file, e.g. "color.surface.editor", "size.toolRail.button", "font.size.title".
class Tokens {
public:
    static Tokens load(const QString& path, ThemeMode mode);

    QColor color(const QString& key) const;
    int size(const QString& key) const;
    QString string(const QString& key) const;
    // Every token as text, ready to substitute into the style sheet (colors as rgba()).
    const QHash<QString, QString>& cssValues() const { return css_; }

private:
    QHash<QString, QColor> colors_;
    QHash<QString, QVariant> values_;
    QHash<QString, QString> css_;
};

} // namespace pe
