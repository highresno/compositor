#include "theme/Theme.h"

#include <QApplication>
#include <QFile>
#include <QPalette>
#include <QRegularExpression>
#include <QtDebug>

namespace pe {

Theme& Theme::instance() {
    static Theme theme;
    return theme;
}

void Theme::apply(QApplication& app, ThemeMode mode) {
    mode_ = mode;
    tokens_ = Tokens::load(QStringLiteral(":/theme/tokens.json"), mode);

    QPalette palette;
    const QColor ink = tokens_.color(QStringLiteral("color.ink"));
    const QColor editor = tokens_.color(QStringLiteral("color.surface.editor"));
    const QColor raised = tokens_.color(QStringLiteral("color.surface.ruler"));
    const QColor accent = tokens_.color(QStringLiteral("color.accent"));
    palette.setColor(QPalette::Window, editor);
    palette.setColor(QPalette::Base, raised);
    palette.setColor(QPalette::AlternateBase, editor);
    palette.setColor(QPalette::Button, raised);
    palette.setColor(QPalette::WindowText, ink);
    palette.setColor(QPalette::Text, ink);
    palette.setColor(QPalette::ButtonText, ink);
    palette.setColor(QPalette::ToolTipBase, raised);
    palette.setColor(QPalette::ToolTipText, ink);
    palette.setColor(QPalette::Highlight, accent);
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::PlaceholderText, tokens_.color(QStringLiteral("color.ink.muted")));
    palette.setColor(QPalette::Disabled, QPalette::WindowText, tokens_.color(QStringLiteral("color.ink.disabled")));
    palette.setColor(QPalette::Disabled, QPalette::Text, tokens_.color(QStringLiteral("color.ink.disabled")));
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, tokens_.color(QStringLiteral("color.ink.disabled")));
    app.setPalette(palette);
    app.setFont(font(FontRole::Control));
    app.setStyleSheet(styleSheet());
    emit changed();
}

QFont Theme::font(FontRole role) {
    const Tokens& t = instance().tokens_;
    QFont font(t.string(QStringLiteral("font.family")));
    font.setFamilies({t.string(QStringLiteral("font.family")), t.string(QStringLiteral("font.familyFallback"))});
    switch (role) {
    case FontRole::Title:
        font.setPixelSize(t.size(QStringLiteral("font.size.title")));
        font.setWeight(QFont::Weight(t.size(QStringLiteral("font.weight.title"))));
        break;
    case FontRole::Control:
        font.setPixelSize(t.size(QStringLiteral("font.size.control")));
        font.setWeight(QFont::Weight(t.size(QStringLiteral("font.weight.control"))));
        break;
    case FontRole::ControlStrong:
        font.setPixelSize(t.size(QStringLiteral("font.size.control")));
        font.setWeight(QFont::Weight(t.size(QStringLiteral("font.weight.title"))));
        break;
    case FontRole::Small:
        font.setPixelSize(t.size(QStringLiteral("font.size.small")));
        break;
    case FontRole::Caption:
        font.setPixelSize(t.size(QStringLiteral("font.size.caption")));
        break;
    case FontRole::LayerName:
        font.setPixelSize(t.size(QStringLiteral("font.size.layerName")));
        break;
    }
    return font;
}

// app.qss with every {{token}} replaced by its value; an unknown token is reported and left visible.
QString Theme::styleSheet() const {
    QFile file(QStringLiteral(":/theme/app.qss"));
    if (!file.open(QIODevice::ReadOnly)) return {};
    QString sheet = QString::fromUtf8(file.readAll());
    static const QRegularExpression placeholder(QStringLiteral("\\{\\{([A-Za-z0-9_.]+)\\}\\}"));
    QString result;
    qsizetype last = 0;
    for (auto it = placeholder.globalMatch(sheet); it.hasNext();) {
        const auto match = it.next();
        result += sheet.mid(last, match.capturedStart() - last);
        const QString key = match.captured(1);
        const auto value = tokens_.cssValues().constFind(key);
        if (value == tokens_.cssValues().constEnd()) {
            qWarning() << "Style sheet uses unknown token" << key;
            result += match.captured(0);
        } else {
            result += *value;
        }
        last = match.capturedEnd();
    }
    result += sheet.mid(last);
    return result;
}

} // namespace pe
