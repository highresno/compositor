#include "render/CanvasTextEditor.h"

#include "document/EditorSession.h"
#include "render/CanvasView.h"

#include <QAbstractTextDocumentLayout>
#include <QKeyEvent>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextDocument>
#include <cmath>

namespace pe {

namespace {
// Each character's face name rides on its format, so typed letters take the face of the letter before them.
constexpr int faceProperty = QTextFormat::UserProperty + 1;
} // namespace

CanvasTextEditor::CanvasTextEditor(CanvasView* canvas, EditorSession* session)
    : QTextEdit(canvas), canvas_(canvas), session_(session) {
    setObjectName(QStringLiteral("CanvasTextEditor"));
    setFrameStyle(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setAcceptRichText(false);
    setTabChangesFocus(false);
    setAttribute(Qt::WA_TranslucentBackground);
    viewport()->setAutoFillBackground(false);
    setStyleSheet(QStringLiteral("QTextEdit#CanvasTextEditor { background: transparent; border: none; }"));
    document()->setDocumentMargin(0);
    connect(this, &QTextEdit::textChanged, this, &CanvasTextEditor::readBack);
    connect(this, &QTextEdit::selectionChanged, this, &CanvasTextEditor::readBack);
    connect(this, &QTextEdit::cursorPositionChanged, this, &CanvasTextEditor::readBack);
    rebuild();
    show();
    raise();
    setFocus(Qt::OtherFocusReason);
}

double CanvasTextEditor::scale() const { return canvas_->viewport().pointsPerPixel() * session_->textDraftScale(); }

void CanvasTextEditor::rebuild() {
    const auto& draft = session_->textDraft();
    if (!draft) return;
    rebuilding_ = true;
    const int start = draft->selectionStart, length = draft->selectionLength;
    const double s = scale();
    layoutText(*document(), draft->style, s);
    document()->setUndoRedoEnabled(true);
    // Every letter carries its face's name, which the font itself may not keep.
    {
        QTextCursor all(document());
        const QList<QString> fonts = draft->style.unitFonts();
        for (int index = 0; index < fonts.size(); ++index) {
            all.setPosition(index);
            all.setPosition(index + 1, QTextCursor::KeepAnchor);
            QTextCharFormat format;
            format.setProperty(faceProperty, fonts[index]);
            all.mergeCharFormat(format);
        }
        if (draft->style.content.isEmpty()) {
            QTextCharFormat format = all.charFormat();
            format.setProperty(faceProperty, draft->style.fontName);
            all.setCharFormat(format);
            setCurrentCharFormat(format);
        }
    }
    if (draft->style.boxSize) {
        setLineWrapMode(QTextEdit::FixedPixelWidth);
        setLineWrapColumnOrWidth(std::max(1, int(std::lround((draft->style.boxSize->width() - 2 * TextStyle::padding) * s))));
    } else {
        setLineWrapMode(QTextEdit::NoWrap);
    }
    QTextCursor cursor(document());
    const int count = int(draft->style.content.size());
    cursor.setPosition(std::clamp(start, 0, count));
    cursor.setPosition(std::clamp(start + length, 0, count), QTextCursor::KeepAnchor);
    setTextCursor(cursor);
    QPalette colors = palette();
    colors.setColor(QPalette::Text, draft->style.color);
    colors.setColor(QPalette::Base, Qt::transparent);
    setPalette(colors);
    laidOutScale_ = s;
    rebuilding_ = false;
    place();
}

void CanvasTextEditor::place() {
    const auto& draft = session_->textDraft();
    if (!draft) return;
    if (std::abs(scale() - laidOutScale_) > 1e-6) {
        rebuild();
        return;
    }
    const double s = scale();
    const QRectF box = session_->textDraftRect();
    const QPointF corner = canvas_->viewPoint(box.topLeft());
    const double top = textTopOffset(*document(), draft->style, s);
    const QSizeF laid = document()->documentLayout()->documentSize();
    const double width = draft->style.boxSize ? (draft->style.boxSize->width() - 2 * TextStyle::padding) * s
                                              : std::max(laid.width(), document()->idealWidth()) + draft->style.fontSize * s * 0.1 + 4;
    const double height = std::max(laid.height(), draft->style.lineHeight() * s) + 2;
    const QPointF at = corner + QPointF(TextStyle::padding * s, TextStyle::padding * s + top);
    setGeometry(QRect(QPoint(int(std::floor(at.x())), int(std::floor(at.y()))), QSize(int(std::ceil(width)) + 2, int(std::ceil(height)))));
    verticalScrollBar()->setValue(0);
    horizontalScrollBar()->setValue(0);
}

void CanvasTextEditor::readBack() {
    if (rebuilding_ || !session_->textDraft()) return;
    TextStyle style = session_->textDraft()->style;
    const QString content = toPlainText();
    QList<QColor> colors(content.size(), style.color);
    QList<QString> fonts(content.size(), style.fontName);
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        for (auto it = block.begin(); !it.atEnd(); ++it) {
            const QTextFragment fragment = it.fragment();
            const QTextCharFormat format = fragment.charFormat();
            const QColor color = format.foreground().style() == Qt::NoBrush ? style.color : format.foreground().color();
            const QString face = format.property(faceProperty).toString();
            for (int index = fragment.position(); index < fragment.position() + fragment.length() && index < content.size(); ++index) {
                colors[index] = color;
                if (!face.isEmpty()) fonts[index] = face;
            }
        }
        // A line break takes the letter before it.
        const int separator = block.position() + block.length() - 1;
        if (separator > 0 && separator < content.size()) {
            colors[separator] = colors[separator - 1];
            fonts[separator] = fonts[separator - 1];
        }
    }
    style.content = content;
    style.setUnitFonts(fonts);
    style.setUnitColors(colors);
    const QTextCursor cursor = textCursor();
    session_->editTextDraft(style, cursor.selectionStart(), cursor.selectionEnd() - cursor.selectionStart());
    place();
}

void CanvasTextEditor::keyPressEvent(QKeyEvent* event) {
    // Escape drops the edit; Ctrl+Enter is done.
    if (event->key() == Qt::Key_Escape) {
        session_->cancelText();
        return;
    }
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && (event->modifiers() & Qt::ControlModifier)) {
        session_->finishText();
        return;
    }
    QTextEdit::keyPressEvent(event);
}

void CanvasTextEditor::focusInEvent(QFocusEvent* event) {
    QTextEdit::focusInEvent(event);
    // Typing continues in the face and color of the letter before the caret.
    QTextEdit::ensureCursorVisible();
}

} // namespace pe
