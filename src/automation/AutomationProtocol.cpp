#include "automation/AutomationProtocol.h"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QSettings>

#include <cmath>

namespace pe::Automation {

namespace {

QJsonObject type(const char* name) { return {{QStringLiteral("type"), QString::fromLatin1(name)}}; }
QJsonObject string() { return {{QStringLiteral("type"), QStringLiteral("string")}, {QStringLiteral("minLength"), 1}}; }
QJsonObject uuid() { return {{QStringLiteral("type"), QStringLiteral("string")}, {QStringLiteral("format"), QStringLiteral("uuid")}}; }
QJsonObject number() { return type("number"); }
QJsonObject boolean() { return type("boolean"); }
QJsonObject range(const char* kind, double low, double high) {
    QJsonObject schema = type(kind);
    schema[QStringLiteral("minimum")] = low;
    schema[QStringLiteral("maximum")] = high;
    return schema;
}
QJsonObject dimension() { return range("integer", 1, 30000); }
QJsonObject oneOf(const QStringList& options) { return {{QStringLiteral("enum"), QJsonArray::fromStringList(options)}}; }

using Fields = QList<std::pair<QString, QJsonObject>>;

// A tool: `required` and `optional` arguments in order; the editing ones take the active project's ID first.
QJsonObject make(const QString& name, const QString& description, const Fields& required = {}, const Fields& optional = {},
                 bool active = true, bool readOnly = false) {
    QJsonArray names;
    QJsonObject properties;
    if (active) {
        names.append(QStringLiteral("project_id"));
        properties[QStringLiteral("project_id")] = uuid();
    }
    for (const auto& [key, schema] : required) {
        names.append(key);
        properties[key] = schema;
    }
    for (const auto& [key, schema] : optional) properties[key] = schema;
    return {{QStringLiteral("name"), name},
            {QStringLiteral("description"), description},
            {QStringLiteral("inputSchema"), QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                                                        {QStringLiteral("properties"), properties},
                                                        {QStringLiteral("required"), names},
                                                        {QStringLiteral("additionalProperties"), false}}},
            {QStringLiteral("annotations"), QJsonObject{{QStringLiteral("readOnlyHint"), readOnly}, {QStringLiteral("openWorldHint"), false}}}};
}

QJsonArray buildTools() {
    const QJsonObject transform{{QStringLiteral("type"), QStringLiteral("object")},
                                {QStringLiteral("properties"), QJsonObject{{QStringLiteral("x"), number()},
                                                                           {QStringLiteral("y"), number()},
                                                                           {QStringLiteral("width"), number()},
                                                                           {QStringLiteral("height"), number()},
                                                                           {QStringLiteral("rotation"), number()},
                                                                           {QStringLiteral("flip_x"), boolean()},
                                                                           {QStringLiteral("flip_y"), boolean()}}},
                                {QStringLiteral("additionalProperties"), false}};
    const QJsonObject point{{QStringLiteral("type"), QStringLiteral("object")},
                            {QStringLiteral("properties"), QJsonObject{{QStringLiteral("x"), number()}, {QStringLiteral("y"), number()}}},
                            {QStringLiteral("required"), QJsonArray{QStringLiteral("x"), QStringLiteral("y")}},
                            {QStringLiteral("additionalProperties"), false}};
    QJsonObject points{{QStringLiteral("type"), QStringLiteral("array")},
                       {QStringLiteral("minItems"), 1},
                       {QStringLiteral("maxItems"), 256},
                       {QStringLiteral("items"), point}};
    QJsonObject delay{{QStringLiteral("type"), QJsonArray{QStringLiteral("number"), QStringLiteral("null")}},
                      {QStringLiteral("minimum"), 20},
                      {QStringLiteral("maximum"), 655350}};
    QJsonArray list;
    const auto add = [&](const QJsonObject& tool) { list.append(tool); };
    add(make("list_projects", "List live tabs and identify the active one.", {}, {}, false, true));
    add(make("new_project", "Create a blank canvas in a new tab. Returns its project ID and layer IDs.",
             {{"width", dimension()}, {"height", dimension()}}, {}, false));
    add(make("open_project", "Open a local .comp project in its own tab.", {{"path", string()}}, {}, false));
    add(make("select_project", "Switch to an existing tab from list_projects.", {{"project_id", uuid()}}, {}, false));
    add(make("get_project",
             "Inspect the active project. Layer order is bottom to top. Returns IDs, layer metadata, current adjustment "
             "settings and the supported blend and adjustment names.",
             {}, {}, true, true));
    add(make("list_commands", "Discover the editor’s available menus and tool commands with their current enabled state.", {}, {}, true, true));
    add(make("run_command",
             "Invoke a native editor command by its ID from list_commands. A command that opens a panel or dialog brings "
             "the editor forward for the person to finish it.",
             {{"command_id", string()}}));
    add(make("preview", "Render a flattened PNG preview of the active project, up to 960 pixels on its longer side.", {}, {}, true, true));
    add(make("import_media",
             "Import a local image, GIF, or movie into the active project as a layer. Movie layers link to the original "
             "file. RAW and Photoshop imports may need interaction in the app.",
             {{"path", string()}}));
    add(make("save_project", "Save an already named project to its current .comp file."));
    add(make("save_project_copy", "Write a .comp copy to a new local path, leaving the open tab attached to its current file.",
             {{"path", string()}}));
    add(make("export_png", "Export the full canvas as a flattened PNG to a new local path.", {{"path", string()}}));
    add(make("add_layer", "Add a blank pixel layer or group above the selection.", {},
             {{"kind", oneOf({"pixel", "group"})}, {"name", string()}}));
    add(make("add_text", "Create an editable text layer. Position is the layer’s top-left corner in canvas pixels.",
             {{"text", string()}, {"x", number()}, {"y", number()}, {"font_size", range("number", 1, 2000)}, {"color", string()}},
             {{"font", string()}}));
    add(make("add_shape", "Create an editable rectangle or ellipse in canvas pixels.",
             {{"kind", oneOf({"rectangle", "ellipse"})}, {"x", number()}, {"y", number()}, {"width", dimension()},
              {"height", dimension()}, {"color", string()}}));
    add(make("select_layer", "Select a layer by its ID.", {{"layer_id", uuid()}}));
    add(make("edit_layer",
             "Edit layer appearance and placement in one undo step. Transform coordinates and unrotated dimensions use "
             "canvas pixels, with a top-left origin. Rotation is clockwise in degrees.",
             {{"layer_id", uuid()}},
             {{"name", string()}, {"visible", boolean()}, {"opacity", range("number", 0, 1)}, {"blend_mode", string()},
              {"transform", transform}}));
    add(make("duplicate_layer", "Duplicate a layer using the editor's native duplication rules.", {{"layer_id", uuid()}}));
    add(make("move_layer", "Move a layer one position up or down among its siblings.",
             {{"layer_id", uuid()}, {"direction", oneOf({"up", "down"})}}));
    add(make("delete_layer", "Delete a layer as an undoable edit. Groups and live mask sources are handled in the editor.",
             {{"layer_id", uuid()}}));
    add(make("add_adjustment", "Add a non-destructive adjustment or filter layer, using a kind from get_project.", {{"kind", string()}}));
    add(make("set_adjustment", "Update fields on a native adjustment layer. Read the existing settings with get_project.",
             {{"layer_id", uuid()}, {"settings", type("object")}}));
    add(make("add_mask", "Add a layer mask using the current selection, or fill it to reveal or hide the whole layer.", {},
             {{"reveal", boolean()}}));
    add(make("set_selection", "Select all, deselect, or select a rectangle using canvas pixel coordinates.",
             {{"mode", oneOf({"all", "none", "rectangle"})}},
             {{"x", number()}, {"y", number()}, {"width", number()}, {"height", number()}}));
    add(make("invert_pixels", "Invert the active layer's pixels within the current selection."));
    add(make("brush_stroke", "Paint an undoable stroke using canvas pixel coordinates. The points are in drawing order.",
             {{"points", points}, {"diameter", range("number", 1, 2000)}, {"hardness", range("number", 0, 1)},
              {"opacity", range("number", 0.01, 1)}, {"color", string()}}));
    add(make("select_gif_frame", "Show a GIF frame by one-based position in the filmstrip.",
             {{"frame", QJsonObject{{"type", "integer"}, {"minimum", 1}}}}));
    add(make("set_gif_delay", "Set a uniform GIF frame delay in milliseconds, or pass null to restore original timing.",
             {{"milliseconds", delay}}));
    add(make("undo", "Undo the last edit in the active project."));
    add(make("redo", "Redo the last undone edit in the active project."));
    return list;
}

bool matches(const QJsonValue& value, const QString& kind) {
    if (kind == QLatin1String("object")) return value.isObject();
    if (kind == QLatin1String("string")) return value.isString();
    if (kind == QLatin1String("number")) return value.isDouble() && std::isfinite(value.toDouble());
    if (kind == QLatin1String("integer")) return value.isDouble() && std::isfinite(value.toDouble()) && value.toDouble() == std::round(value.toDouble());
    if (kind == QLatin1String("boolean")) return value.isBool();
    if (kind == QLatin1String("null")) return value.isNull();
    if (kind == QLatin1String("array")) return value.isArray();
    return false;
}

} // namespace

const QJsonArray& tools() {
    static const QJsonArray list = buildTools();
    return list;
}

std::optional<QJsonObject> tool(const QString& name) {
    for (const QJsonValue& entry : tools())
        if (entry[QStringLiteral("name")].toString() == name) return entry.toObject();
    return std::nullopt;
}

QString validate(const QJsonValue& value, const QJsonObject& schema, const QString& label) {
    const QString invalid = QStringLiteral("Invalid %1.").arg(label);
    QStringList kinds;
    if (schema[QStringLiteral("type")].isString()) kinds << schema[QStringLiteral("type")].toString();
    for (const QJsonValue& kind : schema[QStringLiteral("type")].toArray()) kinds << kind.toString();
    if (!kinds.isEmpty() && std::none_of(kinds.begin(), kinds.end(), [&](const QString& kind) { return matches(value, kind); }))
        return invalid;
    if (schema.contains(QStringLiteral("enum"))) {
        if (!value.isString() || !schema[QStringLiteral("enum")].toArray().contains(value)) return invalid;
    }
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        const QJsonObject properties = schema[QStringLiteral("properties")].toObject();
        for (const QJsonValue& key : schema[QStringLiteral("required")].toArray())
            if (!object.contains(key.toString())) return QStringLiteral("Missing required fields in %1.").arg(label);
        if (schema[QStringLiteral("additionalProperties")] == QJsonValue(false))
            for (const QString& key : object.keys())
                if (!properties.contains(key)) return QStringLiteral("Unexpected fields in %1.").arg(label);
        for (auto it = object.begin(); it != object.end(); ++it)
            if (properties.contains(it.key()))
                if (QString problem = validate(it.value(), properties[it.key()].toObject(), it.key()); !problem.isEmpty()) return problem;
    }
    if (value.isArray() && schema.contains(QStringLiteral("items"))) {
        const QJsonArray array = value.toArray();
        if (array.size() < schema[QStringLiteral("minItems")].toInt(0) || array.size() > schema[QStringLiteral("maxItems")].toInt(int(requestLimit)))
            return invalid;
        for (const QJsonValue& item : array)
            if (QString problem = validate(item, schema[QStringLiteral("items")].toObject(), label); !problem.isEmpty()) return problem;
    }
    if (value.isString() && value.toString().size() < schema[QStringLiteral("minLength")].toInt(0)) return invalid;
    if (value.isDouble()) {
        const double number = value.toDouble();
        const double low = schema[QStringLiteral("minimum")].toDouble(-1e12), high = schema[QStringLiteral("maximum")].toDouble(1e12);
        if (std::abs(number) > 1e12 || number < low || number > high) return invalid;
    }
    return {};
}

QString serverName() {
    // The brand's display name, read here without the rest of the app.
    static const QString name = [] {
        QFile file(QStringLiteral(":/brand/brand.json"));
        QString display;
        if (file.open(QIODevice::ReadOnly)) display = QJsonDocument::fromJson(file.readAll()).object()[QStringLiteral("displayName")].toString();
        if (display.isEmpty()) display = QStringLiteral("PhotoEditor");
        QString slug;
        for (const QChar c : display.toLower()) slug += c.isLetterOrNumber() ? c : QChar('-');
        return slug;
    }();
    return name;
}

QString socketName() {
    QString user = qEnvironmentVariable("USERNAME");
    if (user.isEmpty()) user = qEnvironmentVariable("USER");
    const QByteArray hash = QCryptographicHash::hash(user.toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
    return QStringLiteral("%1-mcp-%2").arg(serverName(), QString::fromLatin1(hash));
}

Access access() {
    const QString value = QSettings().value(QStringLiteral("mcpAccess")).toString();
    if (value == QLatin1String("allowed")) return Access::Allowed;
    if (value == QLatin1String("denied")) return Access::Denied;
    return Access::Undecided;
}

void setAccess(Access value) {
    if (value == Access::Undecided) QSettings().remove(QStringLiteral("mcpAccess"));
    else QSettings().setValue(QStringLiteral("mcpAccess"), value == Access::Allowed ? QStringLiteral("allowed") : QStringLiteral("denied"));
}

} // namespace pe::Automation
