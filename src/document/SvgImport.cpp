#include "document/SvgImport.h"

#include "document/Vector.h"

#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QHash>
#include <QPainter>
#include <QRegularExpression>
#include <QSvgRenderer>
#include <QXmlStreamReader>

#include <cmath>
#include <memory>

namespace pe {

namespace {

// A light element tree: the file is read once, then walked with defs and styles at hand.
struct Node {
    QString tag;
    QHash<QString, QString> attributes;
    QList<std::shared_ptr<Node>> children;
    QString text;
    QString attr(const QString& key, const QString& fallback = {}) const { return attributes.value(key, fallback); }
};
using NodePtr = std::shared_ptr<Node>;

NodePtr parseTree(const QByteArray& data, QString* error) {
    QXmlStreamReader xml(data);
    NodePtr root;
    QList<NodePtr> stack;
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            auto node = std::make_shared<Node>();
            node->tag = xml.name().toString();
            for (const QXmlStreamAttribute& a : xml.attributes()) {
                // xlink:href and href alike.
                const QString key = a.name() == QLatin1String("href") ? QStringLiteral("href") : a.qualifiedName().toString();
                node->attributes.insert(key, a.value().toString());
            }
            if (!stack.isEmpty()) stack.last()->children.append(node);
            else root = node;
            stack.append(node);
        } else if (xml.isEndElement()) {
            if (!stack.isEmpty()) stack.removeLast();
        } else if (xml.isCharacters() && !stack.isEmpty()) {
            stack.last()->text += xml.text();
        }
    }
    if (xml.hasError() && !root) *error = xml.errorString();
    return root;
}

// Lengths: numbers with px, pt, pc, mm, cm, in; percentages of `reference`.
double length(const QString& text, double reference = 0, double fallback = 0) {
    static const QRegularExpression pattern(QStringLiteral("^\\s*([-+]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][-+]?\\d+)?)\\s*([a-z%]*)\\s*$"));
    const auto match = pattern.match(text);
    if (!match.hasMatch()) return fallback;
    const double value = match.captured(1).toDouble();
    const QString unit = match.captured(2);
    if (unit.isEmpty() || unit == QLatin1String("px")) return value;
    if (unit == QLatin1String("pt")) return value * 96 / 72;
    if (unit == QLatin1String("pc")) return value * 16;
    if (unit == QLatin1String("mm")) return value * 96 / 25.4;
    if (unit == QLatin1String("cm")) return value * 96 / 2.54;
    if (unit == QLatin1String("in")) return value * 96;
    if (unit == QLatin1String("%")) return value / 100 * reference;
    if (unit == QLatin1String("em")) return value * 16;
    return value;
}

QList<double> numbers(const QString& text) {
    static const QRegularExpression pattern(QStringLiteral("[-+]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][-+]?\\d+)?"));
    QList<double> result;
    for (auto it = pattern.globalMatch(text); it.hasNext();) result.append(it.next().captured().toDouble());
    return result;
}

QTransform parseTransform(const QString& text) {
    QTransform result;
    static const QRegularExpression pattern(QStringLiteral("(matrix|translate|scale|rotate|skewX|skewY)\\s*\\(([^)]*)\\)"));
    for (auto it = pattern.globalMatch(text); it.hasNext();) {
        const auto match = it.next();
        const QString kind = match.captured(1);
        const QList<double> v = numbers(match.captured(2));
        QTransform t;
        if (kind == QLatin1String("matrix") && v.size() >= 6) t = QTransform(v[0], v[1], v[2], v[3], v[4], v[5]);
        else if (kind == QLatin1String("translate") && !v.isEmpty()) t = QTransform::fromTranslate(v[0], v.value(1, 0));
        else if (kind == QLatin1String("scale") && !v.isEmpty()) t = QTransform::fromScale(v[0], v.value(1, v[0]));
        else if (kind == QLatin1String("rotate") && !v.isEmpty()) {
            if (v.size() >= 3) t.translate(v[1], v[2]).rotate(v[0]).translate(-v[1], -v[2]);
            else t.rotate(v[0]);
        } else if (kind == QLatin1String("skewX") && !v.isEmpty()) t.shear(std::tan(v[0] * M_PI / 180), 0);
        else if (kind == QLatin1String("skewY") && !v.isEmpty()) t.shear(0, std::tan(v[0] * M_PI / 180));
        // Each one applies before the ones to its left.
        result = t * result;
    }
    return result;
}

std::optional<QColor> parseColor(QString text, const QColor& current) {
    text = text.trimmed();
    if (text.isEmpty() || text == QLatin1String("none") || text == QLatin1String("transparent")) return std::nullopt;
    if (text == QLatin1String("currentColor")) return current;
    static const QRegularExpression rgb(QStringLiteral("^rgba?\\(([^)]*)\\)$"));
    if (const auto match = rgb.match(text); match.hasMatch()) {
        const QStringList parts = match.captured(1).split(QRegularExpression(QStringLiteral("[,\\s/]+")), Qt::SkipEmptyParts);
        if (parts.size() < 3) return QColor(Qt::black);
        const auto channel = [](const QString& p) { return p.endsWith(u'%') ? p.chopped(1).toDouble() * 2.55 : p.toDouble(); };
        QColor color(std::clamp(int(std::lround(channel(parts[0]))), 0, 255), std::clamp(int(std::lround(channel(parts[1]))), 0, 255),
                     std::clamp(int(std::lround(channel(parts[2]))), 0, 255));
        if (parts.size() > 3) color.setAlphaF(std::clamp(parts[3].endsWith(u'%') ? parts[3].chopped(1).toDouble() / 100 : parts[3].toDouble(), 0.0, 1.0));
        return color;
    }
    QColor color(text);
    if (!color.isValid()) return QColor(Qt::black);
    return color;
}

// The style properties that matter here, inherited down the tree.
struct Style {
    QString fill = QStringLiteral("black"), stroke = QStringLiteral("none");
    double fillOpacity = 1, strokeOpacity = 1, strokeWidth = 1, miterLimit = 4;
    Qt::FillRule fillRule = Qt::WindingFill;
    Qt::PenCapStyle cap = Qt::FlatCap;
    Qt::PenJoinStyle join = Qt::MiterJoin;
    QList<double> dashes;
    QColor color = Qt::black;
    bool visible = true;
};

QHash<QString, QString> declarations(const QString& text) {
    QHash<QString, QString> result;
    for (const QString& part : text.split(u';', Qt::SkipEmptyParts)) {
        const int colon = int(part.indexOf(u':'));
        if (colon > 0) result.insert(part.left(colon).trimmed(), part.mid(colon + 1).trimmed().remove(QStringLiteral("!important")).trimmed());
    }
    return result;
}

struct Sheet {
    // Simple selectors only: .class, #id, tag.
    QHash<QString, QHash<QString, QString>> rules;
    void parse(QString css) {
        css.remove(QRegularExpression(QStringLiteral("/\\*.*?\\*/"), QRegularExpression::DotMatchesEverythingOption));
        static const QRegularExpression rule(QStringLiteral("([^{}]+)\\{([^}]*)\\}"));
        for (auto it = rule.globalMatch(css); it.hasNext();) {
            const auto match = it.next();
            const auto values = declarations(match.captured(2));
            for (QString selector : match.captured(1).split(u',', Qt::SkipEmptyParts)) {
                selector = selector.trimmed();
                auto& target = rules[selector];
                for (auto v = values.cbegin(); v != values.cend(); ++v) target.insert(v.key(), v.value());
            }
        }
    }
};

struct Gradient {
    bool radial = false;
    bool userSpace = false;
    QTransform transform;
    double x1 = 0, y1 = 0, x2 = 1, y2 = 0, cx = 0.5, cy = 0.5, r = 0.5;
    QList<std::pair<double, QColor>> stops;
};

class Importer {
public:
    SvgImport::Result result;
    QString folder;

    void run(const NodePtr& root, const QString& name) {
        if (!root || root->tag != QLatin1String("svg")) {
            result.error = QStringLiteral("The file isn’t an SVG drawing.");
            return;
        }
        indexIds(root);
        // The canvas: the declared size, else the view box, else 300 × 150 (the web's default).
        const QList<double> box = numbers(root->attr(QStringLiteral("viewBox")));
        const bool hasBox = box.size() == 4 && box[2] > 0 && box[3] > 0;
        double width = length(root->attr(QStringLiteral("width")), hasBox ? box[2] : 300, hasBox ? box[2] : 300);
        double height = length(root->attr(QStringLiteral("height")), hasBox ? box[3] : 150, hasBox ? box[3] : 150);
        if (width <= 0 || height <= 0) width = 300, height = 150;
        Document& doc = result.document;
        doc.width = std::clamp(int(std::lround(width)), 1, DocumentLimits::maxSide);
        doc.height = std::clamp(int(std::lround(height)), 1, DocumentLimits::maxSide);
        doc.resolution = 96;
        QTransform base;
        if (hasBox) {
            // preserveAspectRatio's default: fitted and centered.
            const double scale = std::min(width / box[2], height / box[3]);
            base = QTransform::fromTranslate(-box[0], -box[1]) * QTransform::fromScale(scale, scale) *
                   QTransform::fromTranslate((width - box[2] * scale) / 2, (height - box[3] * scale) / 2);
            if (root->attr(QStringLiteral("preserveAspectRatio")).startsWith(QLatin1String("none")))
                base = QTransform::fromTranslate(-box[0], -box[1]) * QTransform::fromScale(width / box[2], height / box[3]);
        }
        viewport_ = QSizeF(hasBox ? box[2] : width, hasBox ? box[3] : height);
        collectStyles(root);
        Style style;
        applyStyle(*root, style);
        for (const NodePtr& child : root->children) walk(*child, base, style, QUuid(), 1);
        if (doc.layers.isEmpty()) result.error = QStringLiteral("The drawing has nothing that can be opened as layers.");
        (void)name;
    }

private:
    void collectStyles(const NodePtr& node) {
        if (node->tag == QLatin1String("style")) sheet_.parse(node->text);
        for (const NodePtr& child : node->children) collectStyles(child);
    }

    void indexIds(const NodePtr& node) {
        if (const QString id = node->attr(QStringLiteral("id")); !id.isEmpty()) ids_.insert(id, node);
        for (const NodePtr& child : node->children) indexIds(child);
    }

    NodePtr byRef(const QString& ref) const {
        QString id = ref.trimmed();
        if (id.startsWith(QLatin1String("url("))) id = id.mid(4, id.indexOf(u')') - 4).trimmed();
        id.remove(u'"').remove(u'\'');
        if (id.startsWith(u'#')) id = id.mid(1);
        return ids_.value(id);
    }

    // The node's own properties: attributes, then the style sheet, then its style attribute (last wins).
    QHash<QString, QString> properties(const Node& node) const {
        QHash<QString, QString> values;
        static const QStringList names{QStringLiteral("fill"), QStringLiteral("stroke"), QStringLiteral("fill-opacity"),
                                       QStringLiteral("stroke-opacity"), QStringLiteral("stroke-width"), QStringLiteral("stroke-linecap"),
                                       QStringLiteral("stroke-linejoin"), QStringLiteral("stroke-miterlimit"), QStringLiteral("stroke-dasharray"),
                                       QStringLiteral("fill-rule"), QStringLiteral("opacity"), QStringLiteral("color"), QStringLiteral("display"),
                                       QStringLiteral("visibility"), QStringLiteral("clip-path"), QStringLiteral("stop-color"),
                                       QStringLiteral("stop-opacity"), QStringLiteral("clip-rule")};
        for (const QString& key : names)
            if (node.attributes.contains(key)) values.insert(key, node.attributes.value(key));
        const auto merge = [&](const QString& selector) {
            const auto found = sheet_.rules.constFind(selector);
            if (found == sheet_.rules.constEnd()) return;
            for (auto it = found->cbegin(); it != found->cend(); ++it) values.insert(it.key(), it.value());
        };
        merge(node.tag);
        for (const QString& cls : node.attr(QStringLiteral("class")).split(u' ', Qt::SkipEmptyParts)) merge(u'.' + cls);
        if (const QString id = node.attr(QStringLiteral("id")); !id.isEmpty()) merge(u'#' + id);
        const auto inline_ = declarations(node.attr(QStringLiteral("style")));
        for (auto it = inline_.cbegin(); it != inline_.cend(); ++it) values.insert(it.key(), it.value());
        return values;
    }

    void applyStyle(const Node& node, Style& style) const {
        const auto p = properties(node);
        if (p.contains(QStringLiteral("color"))) style.color = parseColor(p.value(QStringLiteral("color")), style.color).value_or(style.color);
        if (p.contains(QStringLiteral("fill"))) style.fill = p.value(QStringLiteral("fill"));
        if (p.contains(QStringLiteral("stroke"))) style.stroke = p.value(QStringLiteral("stroke"));
        if (p.contains(QStringLiteral("fill-opacity"))) style.fillOpacity = std::clamp(p.value(QStringLiteral("fill-opacity")).toDouble(), 0.0, 1.0);
        if (p.contains(QStringLiteral("stroke-opacity"))) style.strokeOpacity = std::clamp(p.value(QStringLiteral("stroke-opacity")).toDouble(), 0.0, 1.0);
        if (p.contains(QStringLiteral("stroke-width"))) style.strokeWidth = std::max(0.0, length(p.value(QStringLiteral("stroke-width")), viewport_.width(), 1));
        if (p.contains(QStringLiteral("stroke-miterlimit"))) style.miterLimit = std::max(1.0, p.value(QStringLiteral("stroke-miterlimit")).toDouble());
        if (p.contains(QStringLiteral("fill-rule"))) style.fillRule = p.value(QStringLiteral("fill-rule")) == QLatin1String("evenodd") ? Qt::OddEvenFill : Qt::WindingFill;
        if (p.contains(QStringLiteral("stroke-linecap"))) {
            const QString v = p.value(QStringLiteral("stroke-linecap"));
            style.cap = v == QLatin1String("round") ? Qt::RoundCap : v == QLatin1String("square") ? Qt::SquareCap : Qt::FlatCap;
        }
        if (p.contains(QStringLiteral("stroke-linejoin"))) {
            const QString v = p.value(QStringLiteral("stroke-linejoin"));
            style.join = v == QLatin1String("round") ? Qt::RoundJoin : v == QLatin1String("bevel") ? Qt::BevelJoin : Qt::MiterJoin;
        }
        if (p.contains(QStringLiteral("stroke-dasharray"))) {
            const QString v = p.value(QStringLiteral("stroke-dasharray"));
            style.dashes = v == QLatin1String("none") ? QList<double>{} : numbers(v);
        }
        if (p.value(QStringLiteral("display")) == QLatin1String("none")) style.visible = false;
        if (p.contains(QStringLiteral("visibility"))) style.visible = p.value(QStringLiteral("visibility")) == QLatin1String("visible");
    }

    double opacityOf(const Node& node) const {
        const auto p = properties(node);
        return p.contains(QStringLiteral("opacity")) ? std::clamp(p.value(QStringLiteral("opacity")).toDouble(), 0.0, 1.0) : 1.0;
    }

    std::optional<Gradient> gradient(const NodePtr& node, int depth = 0) const {
        if (!node || depth > 8 || (node->tag != QLatin1String("linearGradient") && node->tag != QLatin1String("radialGradient"))) return std::nullopt;
        // Inherited from the one it refers to, then its own.
        Gradient g = node->attributes.contains(QStringLiteral("href")) ? gradient(byRef(node->attr(QStringLiteral("href"))), depth + 1).value_or(Gradient())
                                                                       : Gradient();
        g.radial = node->tag == QLatin1String("radialGradient");
        const auto has = [&](const char* key) { return node->attributes.contains(QString::fromLatin1(key)); };
        if (has("gradientUnits")) g.userSpace = node->attr(QStringLiteral("gradientUnits")) == QLatin1String("userSpaceOnUse");
        if (has("gradientTransform")) g.transform = parseTransform(node->attr(QStringLiteral("gradientTransform")));
        const auto value = [&](const char* key, double reference, double& out) {
            if (has(key)) out = length(node->attr(QString::fromLatin1(key)), g.userSpace ? reference : 1, out);
        };
        if (!g.userSpace && !node->attributes.contains(QStringLiteral("x2")) && !g.radial && g.x2 == 1 && depth == 0) g.x2 = 1;
        value("x1", viewport_.width(), g.x1);
        value("y1", viewport_.height(), g.y1);
        value("x2", viewport_.width(), g.x2);
        value("y2", viewport_.height(), g.y2);
        value("cx", viewport_.width(), g.cx);
        value("cy", viewport_.height(), g.cy);
        value("r", viewport_.width(), g.r);
        QList<std::pair<double, QColor>> stops;
        for (const NodePtr& child : node->children) {
            if (child->tag != QLatin1String("stop")) continue;
            const auto p = properties(*child);
            QString offset = child->attr(QStringLiteral("offset"), QStringLiteral("0"));
            double at = offset.endsWith(u'%') ? offset.chopped(1).toDouble() / 100 : offset.toDouble();
            at = std::clamp(at, stops.isEmpty() ? 0.0 : stops.last().first, 1.0);
            QColor color = parseColor(p.value(QStringLiteral("stop-color"), QStringLiteral("black")), Qt::black).value_or(QColor(0, 0, 0, 0));
            if (p.contains(QStringLiteral("stop-opacity"))) color.setAlphaF(color.alphaF() * std::clamp(p.value(QStringLiteral("stop-opacity")).toDouble(), 0.0, 1.0));
            stops.append({at, color});
        }
        if (!stops.isEmpty()) g.stops = stops;
        return g;
    }

    // A paint for `spec` (a color, none, or a gradient's url) on a path whose box is `box` in user space, mapped by
    // `toDocument`; `documentBox` is the path's box on the document, which our gradients are fractions of.
    std::optional<VectorPaint> paint(const QString& spec, double opacity, const Style& style, const QRectF& box, const QTransform& toDocument,
                                     const QRectF& documentBox) {
        const QString trimmed = spec.trimmed();
        if (trimmed.startsWith(QLatin1String("url("))) {
            const auto g = gradient(byRef(trimmed));
            if (!g || g->stops.isEmpty()) {
                // A pattern or something unknown: its fallback color after the url, if any.
                const QString fallback = trimmed.mid(trimmed.indexOf(u')') + 1).trimmed();
                if (fallback.isEmpty()) {
                    noteSkipped(QStringLiteral("patterns"));
                    return std::nullopt;
                }
                return paint(fallback, opacity, style, box, toDocument, documentBox);
            }
            if (g->stops.size() == 1) {
                VectorPaint solid = VectorPaint::solid(g->stops.first().second);
                solid.opacity = opacity;
                return solid;
            }
            VectorPaint result;
            result.kind = g->radial ? PaintKind::Radial : PaintKind::Linear;
            result.stops = g->stops;
            result.color = g->stops.first().second;
            result.opacity = opacity;
            // The gradient's points on the document, then as fractions of the path's box there.
            const QTransform units = g->userSpace ? QTransform() : QTransform(box.width(), 0, 0, box.height(), box.left(), box.top());
            const QTransform map = g->transform * units * toDocument;
            const auto fraction = [&](QPointF p) {
                const QPointF d = map.map(p);
                return QPointF(documentBox.width() > 0 ? (d.x() - documentBox.left()) / documentBox.width() : 0.5,
                               documentBox.height() > 0 ? (d.y() - documentBox.top()) / documentBox.height() : 0.5);
            };
            if (g->radial) {
                result.from = fraction(QPointF(g->cx, g->cy));
                // A point on the rim, in the direction where the box is widest.
                const QPointF rim = map.map(QPointF(g->cx + g->r, g->cy)), centre = map.map(QPointF(g->cx, g->cy));
                const double radius = QLineF(centre, rim).length();
                result.to = fraction(map.inverted().map(centre + QPointF(radius, 0)));
            } else {
                result.from = fraction(QPointF(g->x1, g->y1));
                result.to = fraction(QPointF(g->x2, g->y2));
            }
            return result;
        }
        const auto color = parseColor(trimmed, style.color);
        if (!color) return std::nullopt;
        VectorPaint result = VectorPaint::solid(*color);
        result.opacity = opacity * color->alphaF();
        result.color.setAlpha(255);
        return result;
    }

    void noteSkipped(const QString& what) {
        if (!result.skipped.contains(what)) result.skipped.append(what);
    }

    QString layerName(const Node& node, const QString& fallback) const {
        for (const char* key : {"inkscape:label", "data-name", "id"})
            if (const QString v = node.attr(QString::fromLatin1(key)); !v.isEmpty()) return v;
        return fallback;
    }

    QUuid addFolder(const Node& node, const QUuid& parent, double opacity) {
        Layer folder;
        folder.id = QUuid::createUuid();
        folder.isGroup = true;
        folder.name = layerName(node, QStringLiteral("Group"));
        folder.parentID = parent;
        folder.opacity = opacity;
        folder.transform.size = QSizeF(result.document.width, result.document.height);
        result.document.layers.append(folder);
        return folder.id;
    }

    void walk(const Node& node, const QTransform& parentMatrix, Style style, const QUuid& parent, int depth) {
        if (depth > 64) return;
        const QString& tag = node.tag;
        if (tag == QLatin1String("defs") || tag == QLatin1String("style") || tag == QLatin1String("title") || tag == QLatin1String("desc") ||
            tag == QLatin1String("metadata") || tag == QLatin1String("clipPath") || tag == QLatin1String("mask") ||
            tag == QLatin1String("linearGradient") || tag == QLatin1String("radialGradient") || tag == QLatin1String("symbol") ||
            tag == QLatin1String("marker") || tag == QLatin1String("pattern") || tag == QLatin1String("filter") || tag.startsWith(QLatin1String("sodipodi")))
            return;
        applyStyle(node, style);
        if (!style.visible && tag != QLatin1String("g")) return;
        const QTransform matrix = parseTransform(node.attr(QStringLiteral("transform"))) * parentMatrix;
        const double opacity = opacityOf(node);
        if (tag == QLatin1String("g") || tag == QLatin1String("a") || tag == QLatin1String("switch")) {
            if (!style.visible) return;
            // A group of several things becomes a folder; one alone goes straight in, its opacity carried down.
            int drawn = 0;
            for (const NodePtr& child : node.children)
                if (child->tag != QLatin1String("title") && child->tag != QLatin1String("desc")) ++drawn;
            QUuid into = parent;
            double carried = opacity;
            if (drawn > 1 || node.attributes.contains(QStringLiteral("inkscape:label"))) {
                into = addFolder(node, parent, opacity);
                carried = 1;
            }
            const int first = int(result.document.layers.size());
            for (const NodePtr& child : node.children) walk(*child, matrix, style, into, depth + 1);
            if (carried < 1)
                for (int i = first; i < result.document.layers.size(); ++i)
                    if (result.document.layers[i].parentID == into) result.document.layers[i].opacity *= carried;
            applyClip(node, matrix, first, into == parent ? QUuid() : into);
            return;
        }
        if (tag == QLatin1String("use")) {
            const NodePtr target = byRef(node.attr(QStringLiteral("href")));
            if (!target || target.get() == &node) return;
            const QTransform shifted = QTransform::fromTranslate(length(node.attr(QStringLiteral("x"))), length(node.attr(QStringLiteral("y")))) * matrix;
            const int first = int(result.document.layers.size());
            if (target->tag == QLatin1String("symbol")) {
                for (const NodePtr& child : target->children) walk(*child, shifted, style, parent, depth + 1);
            } else {
                walk(*target, shifted, style, parent, depth + 1);
            }
            for (int i = first; i < result.document.layers.size(); ++i) result.document.layers[i].opacity *= opacity;
            return;
        }
        if (tag == QLatin1String("image")) {
            addImage(node, matrix, opacity, parent);
            return;
        }
        if (tag == QLatin1String("text") || tag == QLatin1String("foreignObject")) {
            addRendered(node, parent, tag == QLatin1String("text") ? QStringLiteral("text") : QStringLiteral("embedded HTML"));
            return;
        }
        const std::optional<QPainterPath> shape = shapeOf(node);
        if (!shape) {
            if (tag != QLatin1String("svg")) noteSkipped(tag);
            else for (const NodePtr& child : node.children) walk(*child, matrix, style, parent, depth + 1);
            return;
        }
        addPath(node, *shape, matrix, style, opacity, parent);
    }

    std::optional<QPainterPath> shapeOf(const Node& node) const {
        const QString& tag = node.tag;
        const auto num = [&](const char* key, double reference) { return length(node.attr(QString::fromLatin1(key)), reference, 0); };
        QPainterPath path;
        if (tag == QLatin1String("path")) {
            path = parsePathData(node.attr(QStringLiteral("d")));
        } else if (tag == QLatin1String("rect")) {
            const double x = num("x", viewport_.width()), y = num("y", viewport_.height());
            const double w = num("width", viewport_.width()), h = num("height", viewport_.height());
            if (w <= 0 || h <= 0) return std::nullopt;
            double rx = node.attributes.contains(QStringLiteral("rx")) ? num("rx", viewport_.width()) : -1;
            double ry = node.attributes.contains(QStringLiteral("ry")) ? num("ry", viewport_.height()) : -1;
            if (rx < 0) rx = std::max(0.0, ry);
            if (ry < 0) ry = rx;
            rx = std::min(rx, w / 2), ry = std::min(ry, h / 2);
            if (rx > 0) path.addRoundedRect(QRectF(x, y, w, h), rx, ry);
            else path.addRect(QRectF(x, y, w, h));
        } else if (tag == QLatin1String("circle")) {
            const double r = num("r", viewport_.width());
            if (r <= 0) return std::nullopt;
            path.addEllipse(QPointF(num("cx", viewport_.width()), num("cy", viewport_.height())), r, r);
        } else if (tag == QLatin1String("ellipse")) {
            const double rx = num("rx", viewport_.width()), ry = num("ry", viewport_.height());
            if (rx <= 0 || ry <= 0) return std::nullopt;
            path.addEllipse(QPointF(num("cx", viewport_.width()), num("cy", viewport_.height())), rx, ry);
        } else if (tag == QLatin1String("line")) {
            path.moveTo(num("x1", viewport_.width()), num("y1", viewport_.height()));
            path.lineTo(num("x2", viewport_.width()), num("y2", viewport_.height()));
        } else if (tag == QLatin1String("polyline") || tag == QLatin1String("polygon")) {
            const QList<double> v = numbers(node.attr(QStringLiteral("points")));
            if (v.size() < 4) return std::nullopt;
            path.moveTo(v[0], v[1]);
            for (int i = 2; i + 1 < v.size(); i += 2) path.lineTo(v[i], v[i + 1]);
            if (tag == QLatin1String("polygon")) path.closeSubpath();
        } else {
            return std::nullopt;
        }
        if (path.isEmpty()) return std::nullopt;
        return path;
    }

    void addPath(const Node& node, QPainterPath shape, const QTransform& matrix, const Style& style, double opacity, const QUuid& parent) {
        shape.setFillRule(style.fillRule);
        const QRectF box = shape.boundingRect();
        VectorPath path = VectorPath::fromPainterPath(matrix.map(shape));
        path.fillRule = style.fillRule;
        if (path.isEmpty()) return;
        const QRectF documentBox = path.painterPath().boundingRect();
        VectorStyle vectorStyle;
        if (auto fill = paint(style.fill, style.fillOpacity, style, box, matrix, documentBox)) vectorStyle.fills.append(*fill);
        if (style.strokeWidth > 0)
            if (auto strokePaint = paint(style.stroke, style.strokeOpacity, style, box, matrix, documentBox)) {
                VectorStroke stroke;
                stroke.paint = *strokePaint;
                // Strokes scale with the drawing's transform.
                const double scale = std::sqrt(std::abs(matrix.determinant()));
                stroke.width = style.strokeWidth * scale;
                stroke.cap = style.cap;
                stroke.join = style.join;
                stroke.miterLimit = style.miterLimit;
                for (double dash : style.dashes) stroke.dashes.append(style.strokeWidth > 0 ? dash / style.strokeWidth : dash);
                if (stroke.dashes.size() % 2) stroke.dashes += stroke.dashes;
                vectorStyle.strokes.append(stroke);
            }
        if (vectorStyle.fills.isEmpty() && vectorStyle.strokes.isEmpty()) return;
        Layer layer;
        layer.id = QUuid::createUuid();
        static const QHash<QString, QString> names{{QStringLiteral("path"), QStringLiteral("Path")},
                                                   {QStringLiteral("rect"), QStringLiteral("Rectangle")},
                                                   {QStringLiteral("circle"), QStringLiteral("Circle")},
                                                   {QStringLiteral("ellipse"), QStringLiteral("Ellipse")},
                                                   {QStringLiteral("line"), QStringLiteral("Line")},
                                                   {QStringLiteral("polyline"), QStringLiteral("Polyline")},
                                                   {QStringLiteral("polygon"), QStringLiteral("Polygon")}};
        layer.name = layerName(node, names.value(node.tag, QStringLiteral("Path")));
        layer.parentID = parent;
        layer.opacity = opacity;
        if (!placeVector(layer, path, vectorStyle)) return;
        result.document.layers.append(layer);
        ++result.paths;
        applyClip(node, matrix, int(result.document.layers.size()) - 1, QUuid());
    }

    // A clip-path on an element (or on a group: on each layer it made) becomes a vector mask.
    void applyClip(const Node& node, const QTransform& matrix, int first, const QUuid& folder) {
        const QString ref = properties(node).value(QStringLiteral("clip-path"));
        if (ref.isEmpty() || ref == QLatin1String("none")) return;
        const NodePtr clip = byRef(ref);
        if (!clip || clip->tag != QLatin1String("clipPath")) return;
        QPainterPath area;
        const QTransform clipMatrix = parseTransform(clip->attr(QStringLiteral("transform"))) * matrix;
        for (const NodePtr& child : clip->children) {
            NodePtr shapeNode = child;
            if (child->tag == QLatin1String("use")) shapeNode = byRef(child->attr(QStringLiteral("href")));
            if (!shapeNode) continue;
            if (auto shape = shapeOf(*shapeNode)) area.addPath((parseTransform(shapeNode->attr(QStringLiteral("transform"))) * clipMatrix).map(*shape));
        }
        if (area.isEmpty()) return;
        const VectorPath mask = VectorPath::fromPainterPath(area);
        for (int i = first; i < result.document.layers.size(); ++i) {
            Layer& layer = result.document.layers[i];
            if (layer.isGroup) continue;
            if (!folder.isNull() && layer.parentID != folder && !result.document.descendantIDs(folder).contains(layer.id)) continue;
            if (layer.extra.contains(QStringLiteral("vectorMask"))) continue; // Its own clip came first.
            setVectorMask(layer, mask);
        }
    }

    void addImage(const Node& node, const QTransform& matrix, double opacity, const QUuid& parent) {
        const QString href = node.attr(QStringLiteral("href"));
        QImage image;
        if (href.startsWith(QLatin1String("data:"))) {
            const int comma = int(href.indexOf(u','));
            if (comma > 0) {
                const bool base64 = href.left(comma).contains(QLatin1String("base64"));
                const QByteArray bytes = base64 ? QByteArray::fromBase64(href.mid(comma + 1).toLatin1()) : QByteArray::fromPercentEncoding(href.mid(comma + 1).toUtf8());
                image.loadFromData(bytes);
            }
        } else if (!folder.isEmpty() && !href.contains(QLatin1String("://"))) {
            image.load(QDir(folder).filePath(href));
        }
        if (image.isNull()) {
            noteSkipped(QStringLiteral("linked images"));
            return;
        }
        const double x = length(node.attr(QStringLiteral("x"))), y = length(node.attr(QStringLiteral("y")));
        const double w = length(node.attr(QStringLiteral("width")), viewport_.width(), image.width());
        const double h = length(node.attr(QStringLiteral("height")), viewport_.height(), image.height());
        // Drawn into the document's pixels where it lands, so any transform comes along.
        const QRectF placed = matrix.mapRect(QRectF(x, y, w, h)).intersected(QRectF(0, 0, result.document.width, result.document.height));
        if (placed.isEmpty()) return;
        const QRect pixels = placed.toAlignedRect();
        QImage drawn(pixels.size(), QImage::Format_ARGB32_Premultiplied);
        drawn.fill(Qt::transparent);
        QPainter painter(&drawn);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.setTransform(matrix * QTransform::fromTranslate(-pixels.left(), -pixels.top()));
        painter.drawImage(QRectF(x, y, w, h), image);
        painter.end();
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = layerName(node, QStringLiteral("Image"));
        layer.parentID = parent;
        layer.opacity = opacity;
        layer.image = drawn;
        layer.transform.origin = pixels.topLeft();
        layer.transform.size = pixels.size();
        result.document.layers.append(layer);
    }

    // What can't stay vector, drawn into pixels by Qt's renderer where it has an id to find it by.
    void addRendered(const Node& node, const QUuid& parent, const QString& what) {
        const QString id = node.attr(QStringLiteral("id"));
        if (id.isEmpty() || !renderer_ || !renderer_->elementExists(id)) {
            noteSkipped(what);
            return;
        }
        const QRectF bounds = renderer_->transformForElement(id).mapRect(renderer_->boundsOnElement(id));
        const QSizeF declared = renderer_->defaultSize();
        const QRectF view = renderer_->viewBoxF();
        const QTransform toDocument = view.isEmpty() ? QTransform()
                                                     : QTransform::fromTranslate(-view.left(), -view.top()) *
                                                           QTransform::fromScale(result.document.width / view.width(), result.document.height / view.height());
        (void)declared;
        const QRect pixels = toDocument.mapRect(bounds).toAlignedRect().adjusted(-2, -2, 2, 2).intersected(QRect(0, 0, result.document.width, result.document.height));
        if (pixels.isEmpty()) return;
        QImage image(pixels.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        painter.translate(-pixels.left(), -pixels.top());
        renderer_->render(&painter, id, toDocument.mapRect(bounds));
        painter.end();
        Layer layer;
        layer.id = QUuid::createUuid();
        layer.name = layerName(node, what);
        layer.parentID = parent;
        layer.image = image;
        layer.transform.origin = pixels.topLeft();
        layer.transform.size = pixels.size();
        result.document.layers.append(layer);
    }

public:
    // SVG path data: every command, absolute and relative, arcs as curves.
    static QPainterPath parsePathData(const QString& d) {
        QPainterPath path;
        static const QRegularExpression token(QStringLiteral("([MmLlHhVvCcSsQqTtAaZz])|([-+]?(?:\\d+\\.?\\d*|\\.\\d+)(?:[eE][-+]?\\d+)?)"));
        QList<QVariant> tokens;
        for (auto it = token.globalMatch(d); it.hasNext();) {
            const auto m = it.next();
            if (!m.captured(1).isEmpty()) tokens.append(m.captured(1).at(0));
            else tokens.append(m.captured(2).toDouble());
        }
        QPointF current, start, lastControl;
        QChar command, previous;
        int i = 0;
        const auto isCommand = [&](int at) { return tokens[at].typeId() == QMetaType::QChar; };
        const auto hasNumber = [&] { return i < tokens.size() && !isCommand(i); };
        const auto next = [&]() { return hasNumber() ? tokens[i++].toDouble() : 0.0; };
        while (i < tokens.size()) {
            if (isCommand(i)) command = tokens[i++].toChar();
            else if (command.isNull()) {
                ++i; // A stray number.
                continue;
            }
            const bool relative = command.isLower();
            const QPointF origin = relative ? current : QPointF();
            switch (command.toUpper().unicode()) {
            case 'M': {
                const double x = next(), y = next();
                current = origin + QPointF(x, y);
                path.moveTo(current);
                start = current;
                lastControl = current;
                // Later pairs are lines.
                command = relative ? u'l' : u'L';
                break;
            }
            case 'L': {
                const double x = next(), y = next();
                current = origin + QPointF(x, y);
                path.lineTo(current);
                break;
            }
            case 'H': current.setX((relative ? current.x() : 0) + next()); path.lineTo(current); break;
            case 'V': current.setY((relative ? current.y() : 0) + next()); path.lineTo(current); break;
            case 'C': {
                const double x1 = next(), y1 = next(), x2 = next(), y2 = next(), x = next(), y = next();
                const QPointF c1 = origin + QPointF(x1, y1), c2 = origin + QPointF(x2, y2);
                current = origin + QPointF(x, y);
                path.cubicTo(c1, c2, current);
                lastControl = c2;
                break;
            }
            case 'S': {
                const double x2 = next(), y2 = next(), x = next(), y = next();
                const bool follows = QStringLiteral("CcSs").contains(previous);
                const QPointF c1 = follows ? current * 2 - lastControl : current;
                const QPointF c2 = origin + QPointF(x2, y2);
                current = origin + QPointF(x, y);
                path.cubicTo(c1, c2, current);
                lastControl = c2;
                break;
            }
            case 'Q': {
                const double x1 = next(), y1 = next(), x = next(), y = next();
                const QPointF c = origin + QPointF(x1, y1);
                current = origin + QPointF(x, y);
                path.quadTo(c, current);
                lastControl = c;
                break;
            }
            case 'T': {
                const double x = next(), y = next();
                const bool follows = QStringLiteral("QqTt").contains(previous);
                const QPointF c = follows ? current * 2 - lastControl : current;
                current = origin + QPointF(x, y);
                path.quadTo(c, current);
                lastControl = c;
                break;
            }
            case 'A': {
                const double rx = next(), ry = next(), angle = next(), large = next(), sweep = next(), x = next(), y = next();
                const QPointF end = origin + QPointF(x, y);
                arcTo(path, current, end, rx, ry, angle, large != 0, sweep != 0);
                current = end;
                break;
            }
            case 'Z':
                path.closeSubpath();
                current = start;
                break;
            default: break;
            }
            previous = command;
            // Numbers right after Z belong to no command.
            if (command.toUpper() == u'Z') command = QChar();
        }
        return path;
    }

    // An elliptical arc (SVG's endpoint form) as cubic curves, each a quarter turn at most.
    static void arcTo(QPainterPath& path, QPointF from, QPointF to, double rx, double ry, double angleDegrees, bool large, bool sweep) {
        if (from == to) return;
        rx = std::abs(rx), ry = std::abs(ry);
        if (rx < 1e-9 || ry < 1e-9) {
            path.lineTo(to);
            return;
        }
        const double phi = angleDegrees * M_PI / 180, cosPhi = std::cos(phi), sinPhi = std::sin(phi);
        const double dx = (from.x() - to.x()) / 2, dy = (from.y() - to.y()) / 2;
        const double x1 = cosPhi * dx + sinPhi * dy, y1 = -sinPhi * dx + cosPhi * dy;
        const double lambda = (x1 * x1) / (rx * rx) + (y1 * y1) / (ry * ry);
        if (lambda > 1) rx *= std::sqrt(lambda), ry *= std::sqrt(lambda);
        const double numerator = rx * rx * ry * ry - rx * rx * y1 * y1 - ry * ry * x1 * x1;
        const double denominator = rx * rx * y1 * y1 + ry * ry * x1 * x1;
        double factor = denominator > 0 ? std::sqrt(std::max(0.0, numerator / denominator)) : 0;
        if (large == sweep) factor = -factor;
        const double cx1 = factor * rx * y1 / ry, cy1 = -factor * ry * x1 / rx;
        const double cx = cosPhi * cx1 - sinPhi * cy1 + (from.x() + to.x()) / 2;
        const double cy = sinPhi * cx1 + cosPhi * cy1 + (from.y() + to.y()) / 2;
        const auto angleOf = [](double ux, double uy, double vx, double vy) {
            const double a = std::atan2(ux * vy - uy * vx, ux * vx + uy * vy);
            return a;
        };
        const double theta1 = angleOf(1, 0, (x1 - cx1) / rx, (y1 - cy1) / ry);
        double delta = angleOf((x1 - cx1) / rx, (y1 - cy1) / ry, (-x1 - cx1) / rx, (-y1 - cy1) / ry);
        if (!sweep && delta > 0) delta -= 2 * M_PI;
        if (sweep && delta < 0) delta += 2 * M_PI;
        const int segments = std::max(1, int(std::ceil(std::abs(delta) / (M_PI / 2) - 1e-9)));
        const double step = delta / segments;
        const double k = 4.0 / 3.0 * std::tan(step / 4);
        const auto point = [&](double t) {
            const double x = rx * std::cos(t), y = ry * std::sin(t);
            return QPointF(cosPhi * x - sinPhi * y + cx, sinPhi * x + cosPhi * y + cy);
        };
        const auto derivative = [&](double t) {
            const double x = -rx * std::sin(t), y = ry * std::cos(t);
            return QPointF(cosPhi * x - sinPhi * y, sinPhi * x + cosPhi * y);
        };
        double t = theta1;
        for (int s = 0; s < segments; ++s) {
            const double t2 = t + step;
            const QPointF p1 = point(t), p2 = s + 1 == segments ? to : point(t2);
            path.cubicTo(p1 + derivative(t) * k, p2 - derivative(t2) * k, p2);
            t = t2;
        }
    }

    std::unique_ptr<QSvgRenderer> renderer_;

private:
    QHash<QString, NodePtr> ids_;
    Sheet sheet_;
    QSizeF viewport_;
};

} // namespace

SvgImport::Result SvgImport::read(const QByteArray& data, const QString& name, const QString& folder) {
    QString error;
    const NodePtr root = parseTree(data, &error);
    Importer importer;
    importer.folder = folder;
    importer.renderer_ = std::make_unique<QSvgRenderer>(data);
    if (!error.isEmpty()) {
        importer.result.error = error;
        return importer.result;
    }
    importer.run(root, name);
    if (!importer.result.document.layers.isEmpty()) importer.result.document.activeLayerID = importer.result.document.layers.last().id;
    return importer.result;
}

SvgImport::Result SvgImport::readFile(const QString& path) {
    QFile file(path);
    Result failed;
    if (!file.open(QIODevice::ReadOnly)) {
        failed.error = file.errorString();
        return failed;
    }
    QByteArray data = file.readAll();
    if (path.endsWith(QLatin1String(".svgz"), Qt::CaseInsensitive) || data.startsWith("\x1f\x8b")) {
        // Gzipped: QSvgRenderer reads it; our reader needs it unpacked. Drawn into pixels instead.
        failed.error = QStringLiteral("Compressed SVG");
        return failed;
    }
    return read(data, QFileInfo(path).completeBaseName(), QFileInfo(path).absolutePath());
}

} // namespace pe
