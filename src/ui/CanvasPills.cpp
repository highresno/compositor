#include "ui/CanvasPills.h"

#include "document/EditorSession.h"
#include "icons/IconProvider.h"
#include "theme/Theme.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace pe {

namespace {

int token(const char* name) { return Theme::size(QStringLiteral("size.canvasPill.") + QLatin1String(name)); }

// The rounded pill behind each one's contents.
class Pill : public QWidget {
public:
    using QWidget::QWidget;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const double radius = token("radius");
        painter.setPen(QPen(Theme::color(QStringLiteral("color.canvasPill.border")), 1));
        painter.setBrush(Theme::color(QStringLiteral("color.canvasPill.background")));
        painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }
};

// A white icon, as the pill's text is, whatever the theme.
QPixmap whiteIcon(Icon icon, int size, qreal ratio) {
    QPixmap pixmap = Icons::get(icon).pixmap(QSize(size, size), ratio);
    QPainter painter(&pixmap);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(pixmap.rect(), Theme::color(QStringLiteral("color.canvasPill.title")));
    return pixmap;
}

} // namespace

CanvasPills::CanvasPills(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("CanvasPills"));
    setAttribute(Qt::WA_TranslucentBackground);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, token("bottom"));
    layout->setSpacing(token("gap"));
    hide();
}

void CanvasPills::setSession(EditorSession* session) {
    disconnect(options_);
    disconnect(document_);
    session_ = session;
    if (session_) {
        options_ = connect(session_, &EditorSession::viewOptionsChanged, this, &CanvasPills::rebuild);
        document_ = connect(session_, &EditorSession::documentChanged, this, &CanvasPills::rebuild);
    }
    rebuild();
}

QStringList CanvasPills::titles() const {
    QStringList list;
    for (auto* label : findChildren<QLabel*>(QStringLiteral("CanvasPillTitle")))
        if (!label->parentWidget()->isHidden()) list << label->text();
    return list;
}

QWidget* CanvasPills::pill(int icon, const QString& title, const QString& detail, const QString& closeHelp, std::function<void()> close) {
    auto* pill = new Pill(this);
    pill->setFixedHeight(token("height"));
    auto* row = new QHBoxLayout(pill);
    row->setContentsMargins(token("paddingLeft"), 0, token("paddingRight"), 0);
    row->setSpacing(token("spacing"));
    auto* image = new QLabel(pill);
    image->setPixmap(whiteIcon(Icon(icon), token("icon"), devicePixelRatioF()));
    row->addWidget(image);
    auto* heading = new QLabel(title, pill);
    heading->setObjectName(QStringLiteral("CanvasPillTitle"));
    QFont strong = Theme::font(FontRole::ControlStrong);
    heading->setFont(strong);
    heading->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(Theme::color(QStringLiteral("color.canvasPill.title")).name(QColor::HexArgb)));
    row->addWidget(heading);
    auto* name = new QLabel(pill);
    name->setFont(Theme::font(FontRole::Control));
    name->setStyleSheet(QStringLiteral("color: %1; background: transparent;").arg(Theme::color(QStringLiteral("color.canvasPill.detail")).name(QColor::HexArgb)));
    name->setText(name->fontMetrics().elidedText(detail, Qt::ElideRight, token("detailWidth")));
    name->setToolTip(detail);
    row->addWidget(name);
    auto* button = new QToolButton(pill);
    button->setObjectName(QStringLiteral("CanvasPillClose"));
    button->setAutoRaise(true);
    button->setFocusPolicy(Qt::NoFocus);
    button->setIcon(whiteIcon(Icon::Close, token("closeIcon"), devicePixelRatioF()));
    button->setIconSize(QSize(token("closeIcon"), token("closeIcon")));
    button->setToolTip(closeHelp);
    button->setStyleSheet(QStringLiteral("QToolButton { border: none; background: transparent; padding: 0; }"));
    connect(button, &QToolButton::clicked, this, [close] { close(); });
    row->addWidget(button);
    static_cast<QVBoxLayout*>(layout())->addWidget(pill, 0, Qt::AlignHCenter);
    return pill;
}

void CanvasPills::rebuild() {
    // Rebuilt after the click that may have started this returns.
    QMetaObject::invokeMethod(this, [this] {
        while (QLayoutItem* item = layout()->takeAt(0)) {
            if (QWidget* widget = item->widget()) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }
        if (!session_ || !session_->document()) {
            hide();
            return;
        }
        QPointer<EditorSession> session = session_;
        const QString profile = session_->proofProfile() ? session_->proofProfile()->name : QString();
        int count = 0;
        if (session_->proofsColors()) {
            pill(int(Icon::Print), tr("CMYK Proof"), profile, tr("Show the document's own colors again"),
                 [session] { if (session) session->setProofsColors(false); });
            ++count;
        }
        if (session_->showsGamutWarning()) {
            pill(int(Icon::Warning), tr("CMYK Gamut Warning"), profile, tr("Stop marking colors the profile can't print"),
                 [session] { if (session) session->setShowsGamutWarning(false); });
            ++count;
        }
        if (const QUuid id = session_->maskAloneLayerID(); !id.isNull()) {
            const Layer* layer = session_->document()->layer(id);
            pill(int(Icon::Mask), tr("Layer Mask"), layer ? layer->name : QString(),
                 tr("Show the image again (or Alt-click the mask thumbnail)"), [session] { if (session) session->stopViewingMaskAlone(); });
            ++count;
        }
        setVisible(count > 0);
        if (count) {
            adjustSize();
            raise();
        }
    }, Qt::QueuedConnection);
}

} // namespace pe
