#include "ui/FontPicker.h"

#include "document/Text.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"

#include <QApplication>
#include <QDateTime>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHash>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScreen>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace pe {

namespace {

int token(const char* key) { return int(Theme::size(QString::fromLatin1(key))); }

const QString multiple = QStringLiteral("(Multiple)");

// Each face's name set in that face, made once. Faces that can't draw their own name (symbol fonts) keep the list's
// font, so the name stays readable.
std::optional<QFont> styledFont(const QString& name) {
    static QHash<QString, std::optional<QFont>> made;
    const auto found = made.constFind(name);
    if (found != made.constEnd()) return *found;
    QFont font = FontFaces::font(name);
    font.setPixelSize(Theme::font(FontRole::Control).pixelSize() > 0 ? Theme::font(FontRole::Control).pixelSize() : 13);
    const QFontMetrics metrics(font);
    bool draws = true;
    for (QChar c : name)
        if (c.isLetter() && !metrics.inFont(c)) {
            draws = false;
            break;
        }
    std::optional<QFont> result = draws ? std::optional(font) : std::nullopt;
    made.insert(name, result);
    return result;
}

// A face's row: its name inset from the edges, on a rounded highlight when it's the one highlighted.
class FaceDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const QRectF row = QRectF(option.rect).adjusted(token("size.fontList.highlightInset"), 1, -token("size.fontList.highlightInset"), -1);
        if (option.state & QStyle::State_Selected) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(Theme::color(QStringLiteral("color.commandPalette.chosen")));
            const double radius = token("size.fontList.rowRadius");
            painter->drawRoundedRect(row, radius, radius);
        }
        const QString name = index.data().toString();
        painter->setFont(styledFont(name).value_or(Theme::font(FontRole::Control)));
        painter->setPen(Theme::color(QStringLiteral("color.ink")));
        const QRectF text = QRectF(option.rect).adjusted(token("size.fontList.rowPaddingX"), 0, -token("size.fontList.rowPaddingX"), 0);
        painter->drawText(text, Qt::AlignVCenter | Qt::AlignLeft, painter->fontMetrics().elidedText(name, Qt::ElideRight, int(text.width())));
        painter->restore();
    }
    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        return QSize(QStyledItemDelegate::sizeHint(option, index).width(), token("size.fontList.rowHeight"));
    }
};

} // namespace

FontListPopup::FontListPopup(const QStringList& names, const QString& selected, QWidget* parent)
    : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint), names_(names), selected_(selected) {
    setObjectName(QStringLiteral("FontList"));
    setAttribute(Qt::WA_StyledBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);

    // The search box: a thin accent border, a magnifier, and a clear button while something's typed.
    auto* top = new QWidget(this);
    top->setFixedHeight(token("size.fontList.searchHeight"));
    auto* topLayout = new QHBoxLayout(top);
    const int margin = token("size.fontList.searchMargin");
    topLayout->setContentsMargins(margin, margin, margin, margin);
    auto* box = new QFrame(top);
    box->setObjectName(QStringLiteral("FontListSearch"));
    box->setAttribute(Qt::WA_StyledBackground);
    auto* boxLayout = new QHBoxLayout(box);
    boxLayout->setContentsMargins(token("size.fontList.searchPaddingX"), 0, token("size.fontList.searchPaddingX"), 0);
    boxLayout->setSpacing(token("size.fontList.searchSpacing"));
    auto* icon = new QLabel(box);
    const int iconSize = token("size.fontList.searchIcon");
    icon->setPixmap(Icons::get(Icon::Search).pixmap(iconSize, iconSize));
    boxLayout->addWidget(icon);
    field_ = new QLineEdit(box);
    field_->setObjectName(QStringLiteral("FontListField"));
    field_->setPlaceholderText(tr("Search Fonts"));
    field_->setFrame(false);
    field_->installEventFilter(this);
    boxLayout->addWidget(field_, 1);
    clear_ = new QToolButton(box);
    clear_->setObjectName(QStringLiteral("FontListClear"));
    clear_->setIcon(Icons::get(Icon::Close));
    clear_->setIconSize(QSize(iconSize, iconSize));
    clear_->setAutoRaise(true);
    clear_->setFocusPolicy(Qt::NoFocus);
    clear_->setToolTip(tr("Clear search"));
    clear_->hide();
    boxLayout->addWidget(clear_);
    topLayout->addWidget(box);
    column->addWidget(top);
    auto* line = new QFrame(this);
    line->setObjectName(QStringLiteral("CommandPaletteDivider"));
    line->setFixedHeight(1);
    column->addWidget(line);

    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("FontListList"));
    list_->setItemDelegate(new FaceDelegate(list_));
    list_->setFrameShape(QFrame::NoFrame);
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setUniformItemSizes(true);
    list_->setMouseTracking(true);
    column->addWidget(list_, 1);

    connect(field_, &QLineEdit::textChanged, this, &FontListPopup::filter);
    connect(clear_, &QToolButton::clicked, this, [this] {
        field_->clear();
        field_->setFocus();
    });
    connect(list_, &QListWidget::itemEntered, this, [this](QListWidgetItem* item) { highlight(list_->row(item), false); });
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { dismiss(item->text()); });
    list_->addItems(names_);
}

void FontListPopup::open(QWidget* anchor) {
    const QRect control(anchor->mapToGlobal(QPoint(0, 0)), anchor->size());
    const QScreen* screen = anchor->screen();
    const QRect visible = screen ? screen->availableGeometry() : control.adjusted(-1000, -1000, 1000, 1000);
    const int gap = token("size.fontList.gap");
    const int below = visible.bottom() - control.bottom() - gap, above = control.top() - visible.top() - gap;
    const bool down = below >= token("size.fontList.minHeight") || below >= above;
    const int height = std::min(token("size.fontList.height"), down ? below : above);
    const int width = std::max(token("size.fontList.width"), control.width());
    const int x = std::clamp(control.left(), visible.left(), std::max(visible.left(), visible.right() - width));
    const int y = down ? control.bottom() + gap : control.top() - gap - height;
    setGeometry(x, y, width, std::max(height, token("size.fontList.searchHeight") * 2));
    show();
    raise();
    activateWindow();
    field_->setFocus();
    if (const int row = int(names_.indexOf(selected_)); row >= 0) {
        list_->setCurrentRow(row);
        list_->scrollToItem(list_->item(row), QAbstractItemView::PositionAtCenter);
    }
}

void FontListPopup::dismiss(const QString& name) {
    if (done_) return;
    done_ = true;
    emit finished(name);
    close();
}

void FontListPopup::hideEvent(QHideEvent* event) {
    QFrame::hideEvent(event);
    // A click elsewhere puts the text back.
    dismiss(QString());
}

void FontListPopup::highlight(int row, bool scrolling) {
    if (row < 0 || row >= list_->count()) return;
    if (list_->currentRow() != row) list_->setCurrentRow(row);
    if (scrolling) list_->scrollToItem(list_->item(row));
    emit highlighted(list_->item(row)->text());
}

// Only the faces whose names hold every word typed, the first one highlighted for Return.
void FontListPopup::filter() {
    const QString query = field_->text();
    clear_->setVisible(!query.isEmpty());
    list_->clear();
    for (const QString& name : names_)
        if (FontFaces::matches(name, query)) list_->addItem(name);
    if (list_->count() > 0) {
        list_->setCurrentRow(0);
        list_->scrollToTop();
    }
}

bool FontListPopup::eventFilter(QObject* watched, QEvent* event) {
    if (watched == field_ && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        switch (key->key()) {
        case Qt::Key_Down: highlight(std::min(list_->count() - 1, list_->currentRow() + 1), true); return true;
        case Qt::Key_Up: highlight(std::max(0, list_->currentRow() - 1), true); return true;
        case Qt::Key_Return:
        case Qt::Key_Enter: {
            const int row = list_->currentRow() >= 0 ? list_->currentRow() : 0;
            if (row < list_->count()) dismiss(list_->item(row)->text());
            return true;
        }
        case Qt::Key_Escape:
            // Escape clears a search first, then closes the list.
            if (field_->text().isEmpty()) dismiss(QString());
            else field_->clear();
            return true;
        default: break;
        }
    }
    return QFrame::eventFilter(watched, event);
}

FontPicker::FontPicker(QWidget* parent) : QComboBox(parent) {
    setObjectName(QStringLiteral("TypeFont"));
    setAccessibleName(tr("Font"));
    setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    setMinimumContentsLength(4);
}

void FontPicker::setFontName(const QString& name) {
    // While the list is open the text shows faces on trial; the control keeps the one it opened on.
    if (popup_) return;
    name_ = name;
    if (!name.isEmpty()) inUse_.insert(name);
    clear();
    addItem(name.isEmpty() ? multiple : name);
}

void FontPicker::showPopup() {
    // A click on the control while the list is open closes it first; it shouldn't open again straight away.
    if (popup_ || QDateTime::currentMSecsSinceEpoch() - closedAt_ < 250 || !isEnabled()) return;
    QStringList names = FontFaces::names();
    for (const QString& face : std::as_const(inUse_))
        if (!names.contains(face)) names.append(face);
    std::sort(names.begin(), names.end(), [](const QString& a, const QString& b) { return a.compare(b, Qt::CaseInsensitive) < 0; });
    popup_ = new FontListPopup(names, name_, this);
    connect(popup_, &FontListPopup::highlighted, this, &FontPicker::previewed);
    connect(popup_, &FontListPopup::finished, this, [this](const QString& chosen) {
        closedAt_ = QDateTime::currentMSecsSinceEpoch();
        popup_ = nullptr;
        if (chosen.isEmpty()) {
            emit reverted();
            setFontName(name_);
            return;
        }
        setFontName(chosen);
        emit this->chosen(chosen);
    });
    popup_->open(this);
}

void FontPicker::hidePopup() {
    if (popup_) popup_->dismiss(QString());
    QComboBox::hidePopup();
}

} // namespace pe
