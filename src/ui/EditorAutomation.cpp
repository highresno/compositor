#include "ui/EditorAutomation.h"

#include "automation/AutomationProtocol.h"
#include "document/AdjustmentJson.h"
#include "document/BlendMode.h"
#include "document/Flatten.h"
#include "document/Gif.h"
#include "document/Movie.h"
#include "document/ProjectStore.h"
#include "document/Shape.h"
#include "document/Text.h"
#include "ui/MainWindow.h"
#include "document/EditorSession.h"

#include <QApplication>
#include <QBuffer>
#include <QDateTime>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>

#include <cmath>

namespace pe {

namespace {


QJsonValue idValue(const QUuid& id) { return id.isNull() ? QJsonValue(QJsonValue::Null) : QJsonValue(id.toString(QUuid::WithoutBraces)); }

} // namespace

EditorAutomation::EditorAutomation(MainWindow* window) : QObject(window), window_(window) {}

bool EditorAutomation::isListening() const { return server_ && server_->isListening(); }

bool EditorAutomation::listen() {
    if (isListening()) return true;
    const QString name = Automation::socketName();
    // Another copy of the editor already answers: it takes the requests.
    QLocalSocket probe;
    probe.connectToServer(name);
    if (probe.waitForConnected(200)) {
        probe.disconnectFromServer();
        return false;
    }
    QLocalServer::removeServer(name); // A socket file left by an editor that quit without cleaning up.
    server_ = new QLocalServer(this);
    server_->setSocketOptions(QLocalServer::UserAccessOption);
    if (!server_->listen(name)) {
        delete server_;
        server_ = nullptr;
        return false;
    }
    connect(server_, &QLocalServer::newConnection, this, &EditorAutomation::accept);
    return true;
}

void EditorAutomation::accept() {
    while (QLocalSocket* socket = server_->nextPendingConnection()) {
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
        auto buffer = std::make_shared<QByteArray>();
        connect(socket, &QLocalSocket::readyRead, this, [this, socket, buffer] {
            *buffer += socket->readAll();
            if (buffer->size() > Automation::requestLimit) {
                socket->abort();
                return;
            }
            const qsizetype end = buffer->indexOf('\n');
            if (end < 0) return;
            const QJsonObject request = QJsonDocument::fromJson(buffer->left(end)).object();
            buffer->clear();
            QPointer<QLocalSocket> guarded(socket);
            handle(request, [guarded](const QJsonObject& answer) {
                if (!guarded) return;
                guarded->write(QJsonDocument(answer).toJson(QJsonDocument::Compact) + '\n');
                guarded->flush();
            });
        });
    }
}

void EditorAutomation::authorize() {
    if (Automation::access() == Automation::Access::Undecided) {
        if (QApplication::activeModalWidget()) throw Failure{tr("Close the current dialog and try the MCP request again.")};
        bool allowed = false;
        if (askHook_) {
            allowed = askHook_();
        } else {
            QMessageBox box(QMessageBox::Question, tr("Allow MCP control?"),
                            tr("Local MCP clients can view and edit open projects, import media, and save or export your work. "
                               "You can change this in Settings › General."),
                            QMessageBox::NoButton, window_);
            QPushButton* deny = box.addButton(tr("Don’t Allow"), QMessageBox::RejectRole);
            QPushButton* allow = box.addButton(tr("Allow"), QMessageBox::AcceptRole);
            box.setDefaultButton(allow);
            box.setEscapeButton(deny);
            window_->raise();
            window_->activateWindow();
            box.exec();
            allowed = box.clickedButton() == allow;
        }
        if (Automation::access() == Automation::Access::Undecided)
            Automation::setAccess(allowed ? Automation::Access::Allowed : Automation::Access::Denied);
    }
    if (Automation::access() != Automation::Access::Allowed)
        throw Failure{tr("MCP control is off. Turn on Allow MCP control in Settings › General.")};
}

void EditorAutomation::handle(const QJsonObject& request, const Reply& reply) {
    if (handling_) {
        reply({{QStringLiteral("error"), tr("The editor is handling another request. Try again when it finishes.")}});
        return;
    }
    handling_ = true;
    bool answered = false;
    const Reply once = [this, reply](const QJsonObject& answer) {
        handling_ = false;
        reply(answer);
    };
    QJsonObject answer;
    try {
        const double now = double(QDateTime::currentSecsSinceEpoch());
        const double deadline = request[QStringLiteral("deadline")].toDouble(-1);
        if (deadline < now || deadline > now + 300 || !request[QStringLiteral("action")].isString() ||
            !request[QStringLiteral("arguments")].isObject())
            throw Failure{tr("Invalid request.")};
        authorize();
        if (deadline < double(QDateTime::currentSecsSinceEpoch())) throw Failure{tr("The MCP request expired. Send it again.")};
        const QString action = request[QStringLiteral("action")].toString();
        const QJsonObject args = request[QStringLiteral("arguments")].toObject();
        const auto definition = Automation::tool(action);
        if (!definition) throw Failure{tr("Unknown operation.")};
        // Checked again here: the socket takes requests from anything this account runs.
        if (const QString problem = Automation::validate(args, (*definition)[QStringLiteral("inputSchema")].toObject(), QStringLiteral("arguments"));
            !problem.isEmpty())
            throw Failure{problem};
        const QJsonObject result = perform(action, args, once, answered);
        if (answered) return;
        answer = {{QStringLiteral("result"), result}};
    } catch (const Failure& failure) {
        if (answered) return;
        answer = {{QStringLiteral("error"), failure.message}};
    }
    once(answer);
}

bool EditorAutomation::busy() const {
    const EditorSession* session = window_->session_;
    return !window_->canSwitch() || QApplication::activeModalWidget() || session->adjustmentEdit() || session->colorRange() ||
           session->textDraft() || (window_->adjustmentPanel_ && window_->adjustmentPanel_->isVisible());
}

QJsonObject EditorAutomation::layerInfo(const Layer& layer) const {
    const LayerTransform& t = layer.transform;
    QString kind = QStringLiteral("pixel");
    if (layer.isGroup) kind = QStringLiteral("group");
    else if (layer.hasAdjustment()) kind = QStringLiteral("adjustment");
    else if (layer.isSmartObject()) kind = QStringLiteral("smart_object");
    else if (Movie::link(layer)) kind = QStringLiteral("video");
    else if (Gif::isAnimated(layer)) kind = QStringLiteral("gif");
    else if (layer.hasText()) kind = QStringLiteral("text");
    else if (layer.hasShape()) kind = QStringLiteral("shape");
    QJsonValue adjustment = QJsonValue::Null;
    if (layer.hasAdjustment()) {
        const QJsonObject record = layer.extra[QStringLiteral("adjustment")].toObject();
        const auto settings = AdjustmentJson::decode(record);
        adjustment = settings ? AdjustmentJson::encode(*settings, record) : record;
    }
    QJsonValue text = QJsonValue::Null, shape = QJsonValue::Null;
    if (const auto style = liveText(layer))
        text = QJsonObject{{QStringLiteral("content"), style->content},
                           {QStringLiteral("font"), style->fontName},
                           {QStringLiteral("font_size"), style->fontSize},
                           {QStringLiteral("color"), style->color.name()}};
    if (const auto style = liveShape(layer))
        shape = QJsonObject{{QStringLiteral("kind"), shapeKindName(style->kind)}, {QStringLiteral("color"), style->color.name()}};
    return {{QStringLiteral("id"), idValue(layer.id)},
            {QStringLiteral("name"), layer.name},
            {QStringLiteral("parent_id"), idValue(layer.parentID)},
            {QStringLiteral("visible"), layer.visible},
            {QStringLiteral("kind"), kind},
            {QStringLiteral("opacity"), layer.opacity},
            {QStringLiteral("blend_mode"), blendModeName(layer.blendMode)},
            {QStringLiteral("has_mask"), layer.mask.has_value()},
            {QStringLiteral("transform"), QJsonObject{{QStringLiteral("x"), t.origin.x()},
                                                      {QStringLiteral("y"), t.origin.y()},
                                                      {QStringLiteral("width"), t.size.width()},
                                                      {QStringLiteral("height"), t.size.height()},
                                                      {QStringLiteral("rotation"), t.rotation},
                                                      {QStringLiteral("flip_x"), t.flipX},
                                                      {QStringLiteral("flip_y"), t.flipY}}},
            {QStringLiteral("adjustment"), adjustment},
            {QStringLiteral("text_style"), text},
            {QStringLiteral("shape_style"), shape}};
}

QJsonObject EditorAutomation::project(const void* opaque) const {
    const auto* page = static_cast<const MainWindow::Page*>(opaque);
    const EditorSession* session = page->session;
    QJsonArray layers, kinds, modes;
    QJsonValue canvas = QJsonValue::Null;
    if (const auto& document = session->document()) {
        for (const Layer& layer : document->layers) layers.append(layerInfo(layer));
        canvas = QJsonObject{{QStringLiteral("width"), document->width},
                             {QStringLiteral("height"), document->height},
                             {QStringLiteral("resolution"), document->resolution}};
    }
    for (int i = 0; i <= int(lastLayerKind); ++i) kinds.append(AdjustmentJson::kindName(AdjustmentKind(i)));
    for (int i = 0; i <= int(BlendMode::Luminosity); ++i) modes.append(blendModeName(BlendMode(i)));
    const Layer* active = session->activeLayer();
    const Layer* gif = session->gifLayer();
    return {{QStringLiteral("id"), idValue(page->id)},
            {QStringLiteral("title"), window_->pageTitle(page)},
            {QStringLiteral("modified"), session->isModified()},
            {QStringLiteral("canvas"), canvas},
            {QStringLiteral("active_layer_id"), active ? idValue(active->id) : QJsonValue(QJsonValue::Null)},
            {QStringLiteral("layers"), layers},
            {QStringLiteral("adjustment_kinds"), kinds},
            {QStringLiteral("blend_modes"), modes},
            {QStringLiteral("gif_frame_count"), gif ? int(Gif::frames(*gif).size()) : 0}};
}

namespace {

double number(const QJsonObject& args, const char* key) {
    const QJsonValue value = args[QString::fromLatin1(key)];
    if (!value.isDouble() || !std::isfinite(value.toDouble()) || std::abs(value.toDouble()) > 1'000'000)
        throw std::invalid_argument(key);
    return value.toDouble();
}

QUuid identifier(const QJsonObject& args, const char* key) {
    const QUuid id = QUuid::fromString(args[QString::fromLatin1(key)].toString());
    if (id.isNull()) throw std::invalid_argument(key);
    return id;
}

QColor color(const QJsonObject& args) {
    const QString hex = args[QStringLiteral("color")].toString();
    bool ok = false;
    const uint value = hex.mid(1).toUInt(&ok, 16);
    if (hex.size() != 7 || !hex.startsWith(QLatin1Char('#')) || !ok) throw std::invalid_argument("color");
    return QColor::fromRgb((value >> 16) & 255, (value >> 8) & 255, value & 255);
}

QJsonObject merged(QJsonObject base, const QJsonObject& updates) {
    for (auto it = updates.begin(); it != updates.end(); ++it) {
        if (it.value().isObject() && base[it.key()].isObject()) base[it.key()] = merged(base[it.key()].toObject(), it.value().toObject());
        else base[it.key()] = it.value();
    }
    return base;
}

} // namespace

QJsonObject EditorAutomation::perform(const QString& action, const QJsonObject& args, const Reply& later, bool& answered) {
    MainWindow* w = window_;
    try {
        if (action == QLatin1String("list_projects")) {
            QJsonArray list;
            for (const MainWindow::Page* page : w->projects_)
                list.append(QJsonObject{{QStringLiteral("id"), idValue(page->id)},
                                        {QStringLiteral("title"), w->pageTitle(page)},
                                        {QStringLiteral("active"), page == w->current_},
                                        {QStringLiteral("modified"), page->session->isModified()},
                                        {QStringLiteral("has_document"), page->session->document().has_value()}});
            return {{QStringLiteral("projects"), list}};
        }
        if (action == QLatin1String("new_project")) {
            if (busy()) throw Failure{tr("Finish the current editor operation first.")};
            const double width = number(args, "width"), height = number(args, "height");
            if (width != std::round(width) || height != std::round(height) || width < 1 || height < 1 || width > 30000 || height > 30000)
                throw Failure{tr("Invalid canvas size.")};
            MainWindow::Page* page = w->addProject(false);
            page->session->newDocument(int(width), int(height), 72, QColor(Qt::white));
            return project(page);
        }
        if (action == QLatin1String("open_project")) {
            if (busy()) throw Failure{tr("Finish the current editor operation first.")};
            const QString path = args[QStringLiteral("path")].toString();
            if (!path.endsWith(QLatin1String(".comp"), Qt::CaseInsensitive) || !QFileInfo(path).isDir())
                throw Failure{tr("Give a .comp project to open.")};
            if (const QString error = w->openProjectAt(path); !error.isEmpty()) throw Failure{error};
            return project(w->current_);
        }
        if (action == QLatin1String("select_project")) {
            if (busy()) throw Failure{tr("Finish the current editor operation first.")};
            const QUuid id = identifier(args, "project_id");
            if (std::none_of(w->projects_.begin(), w->projects_.end(), [&](const MainWindow::Page* page) { return page->id == id; }))
                throw Failure{tr("Project tab was not found.")};
            w->selectProject(id);
            return project(w->current_);
        }

        const QUuid target = identifier(args, "project_id");
        if (std::none_of(w->projects_.begin(), w->projects_.end(), [&](const MainWindow::Page* page) { return page->id == target; }))
            throw Failure{tr("No project has that ID. Call list_projects for the open ones.")};
        if (!w->current_ || w->current_->id != target)
            throw Failure{tr("That project isn't the active tab. Call select_project before editing.")};
        EditorSession* session = w->session_;
        if (action == QLatin1String("get_project")) return project(w->current_);
        const QStringList editorMenus = {tr("Image"), tr("Layer"), tr("Select"), tr("Filter"), tr("View"), tr("Tool")};
        const auto commands = [&] {
            QList<CommandEntry> list;
            for (const CommandEntry& entry : w->commandEntries())
                if (editorMenus.contains(entry.title.section(QStringLiteral(" › "), 0, 0))) list.append(entry);
            return list;
        };
        if (action == QLatin1String("list_commands")) {
            QJsonArray list;
            for (const CommandEntry& entry : commands())
                list.append(QJsonObject{{QStringLiteral("id"), entry.title}, {QStringLiteral("title"), entry.title}, {QStringLiteral("enabled"), entry.enabled}});
            return {{QStringLiteral("commands"), list}};
        }
        if (busy() || !session->document()) throw Failure{tr("Finish the current editor operation and make sure a project is open.")};
        session->commitTransform();
        const Document& document = *session->document();

        if (action == QLatin1String("import_media")) {
            QSet<QUuid> before;
            for (const Layer& layer : document.layers) before.insert(layer.id);
            if (const QString error = w->importFile(args[QStringLiteral("path")].toString(), false); !error.isEmpty()) throw Failure{error};
            QJsonArray inserted;
            if (session->document())
                for (const Layer& layer : session->document()->layers)
                    if (!before.contains(layer.id)) inserted.append(layerInfo(layer));
            if (inserted.isEmpty()) throw Failure{tr("No layer was imported into this tab.")};
            return {{QStringLiteral("layers"), inserted}};
        }
        if (action == QLatin1String("save_project")) {
            if (session->filePath().isEmpty()) throw Failure{tr("Use save_project_copy to write an untitled project.")};
            if (!w->save(false)) throw Failure{tr("The project wasn’t saved.")};
            return project(w->current_);
        }
        if (action == QLatin1String("save_project_copy") || action == QLatin1String("export_png")) {
            const QString path = args[QStringLiteral("path")].toString();
            const QFileInfo file(path);
            if (file.exists() || file.isSymLink()) throw Failure{tr("The destination already exists. Choose a new path.")};
            const QString error = action == QLatin1String("export_png") ? session->exportPng(path) : ProjectStore::save(document, path);
            if (!error.isEmpty()) throw Failure{error};
            return {{QStringLiteral("completed"), true}, {QStringLiteral("path"), path}};
        }
        if (action == QLatin1String("preview")) {
            QImage flat = flattenDocument(document);
            if (std::max(flat.width(), flat.height()) > 960) flat = flat.scaled(960, 960, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            QBuffer buffer;
            buffer.open(QIODevice::WriteOnly);
            flat.convertToFormat(QImage::Format_RGBA8888).save(&buffer, "PNG");
            return {{QStringLiteral("png"), QString::fromLatin1(buffer.data().toBase64())}};
        }
        if (action == QLatin1String("run_command")) {
            const QString id = args[QStringLiteral("command_id")].toString();
            const QList<CommandEntry> list = commands();
            const auto found = std::find_if(list.begin(), list.end(), [&](const CommandEntry& entry) { return entry.title == id && entry.enabled; });
            if (found == list.end()) throw Failure{tr("That editor command is unavailable. Call list_commands to get the current IDs.")};
            const CommandEntry command = *found;
            // Run from the event loop, so a dialog it opens doesn't hold the answer: the answer comes once it's up.
            answered = true;
            QPointer<MainWindow> guarded(w);
            QTimer::singleShot(0, this, [command] { command.perform(); });
            QTimer::singleShot(150, this, [this, guarded, command, later] {
                const bool waiting = guarded && busy();
                // A dialog or panel waits for the person: the editor comes forward so it's seen.
                if (waiting) {
                    guarded->raise();
                    guarded->activateWindow();
                }
                later({{QStringLiteral("result"), QJsonObject{{QStringLiteral("started"), true},
                                                             {QStringLiteral("command"), command.title},
                                                             {QStringLiteral("waiting_for_person"), waiting}}}});
            });
            return {};
        }

        const auto validName = [](const QString& name) {
            if (name.trimmed().isEmpty() || name.toUtf8().size() > 1024) throw Failure{tr("Layer name must contain between 1 and 1024 bytes.")};
            return name.trimmed();
        };
        if (action == QLatin1String("add_layer")) {
            if (document.layers.size() >= 10'000) throw Failure{tr("The document has reached its layer limit.")};
            const QString kind = args[QStringLiteral("kind")].toString(QStringLiteral("pixel"));
            const std::optional<QString> name = args.contains(QStringLiteral("name")) ? std::optional(validName(args[QStringLiteral("name")].toString())) : std::nullopt;
            session->beginEdit(kind == QLatin1String("group") ? QStringLiteral("New Group") : QStringLiteral("New Blank Layer"));
            if (kind == QLatin1String("group")) session->addGroup();
            else session->addBlankLayer();
            if (name && session->activeLayer()) session->renameLayer(session->activeLayer()->id, *name);
            session->endEdit();
        } else if (action == QLatin1String("add_text")) {
            const QString content = args[QStringLiteral("text")].toString();
            if (content.trimmed().isEmpty() || document.layers.size() >= 10'000) throw Failure{tr("Provide non-empty text and a canvas with room for a layer.")};
            TextStyle style = session->currentTextStyle();
            style.content = content;
            style.colorRuns.clear();
            style.fontRuns.clear();
            style.boxSize.reset();
            if (args.contains(QStringLiteral("font"))) {
                const QString font = args[QStringLiteral("font")].toString();
                if (font.toUtf8().size() > 200) throw Failure{tr("Font name is too long.")};
                style.fontName = font;
            }
            style.fontSize = number(args, "font_size");
            style.color = color(args);
            if (!session->addTextLayerAt(QPointF(number(args, "x"), number(args, "y")), style))
                throw Failure{tr("The text layer couldn’t be made.")};
        } else if (action == QLatin1String("add_shape")) {
            if (document.layers.size() >= 10'000) throw Failure{tr("The document has reached its layer limit.")};
            const ShapeKind kind = args[QStringLiteral("kind")].toString() == QLatin1String("ellipse") ? ShapeKind::Ellipse : ShapeKind::Rectangle;
            const QRectF rect(number(args, "x"), number(args, "y"), number(args, "width"), number(args, "height"));
            if (!session->addShapeLayerIn(kind, rect, color(args))) throw Failure{tr("The shape layer couldn’t be made.")};
        } else if (action == QLatin1String("select_layer") || action == QLatin1String("edit_layer") || action == QLatin1String("delete_layer") ||
                   action == QLatin1String("duplicate_layer") || action == QLatin1String("move_layer")) {
            const QUuid id = identifier(args, "layer_id");
            const Layer* layer = document.layer(id);
            if (!layer) throw Failure{tr("Layer was not found.")};
            if (action == QLatin1String("select_layer")) {
                session->selectLayers({id}, id);
            } else if (action == QLatin1String("delete_layer")) {
                const bool source = std::any_of(document.layers.begin(), document.layers.end(), [&](const Layer& other) { return other.maskSourceID == id; });
                if (layer->isGroup || source) throw Failure{tr("Delete groups and live mask sources in the editor to review their dependent layers.")};
                session->deleteLayer(id);
            } else if (action == QLatin1String("duplicate_layer")) {
                session->duplicateLayers({id});
            } else if (action == QLatin1String("move_layer")) {
                session->setActiveLayer(id);
                session->moveActiveLayer(args[QStringLiteral("direction")].toString() == QLatin1String("up") ? 1 : -1);
            } else {
                Layer updated = *layer;
                if (args.contains(QStringLiteral("name"))) updated.name = validName(args[QStringLiteral("name")].toString());
                if (args.contains(QStringLiteral("visible"))) updated.visible = args[QStringLiteral("visible")].toBool();
                if (args.contains(QStringLiteral("opacity"))) updated.opacity = std::clamp(number(args, "opacity"), 0.0, 1.0);
                if (args.contains(QStringLiteral("blend_mode"))) {
                    const auto mode = blendModeFromName(args[QStringLiteral("blend_mode")].toString());
                    if (layer->isGroup || !mode) throw Failure{tr("Blend mode must be listed in get_project and applies to non-group layers.")};
                    updated.blendMode = *mode;
                }
                if (args.contains(QStringLiteral("transform"))) {
                    if (layer->isGroup || layer->hasAdjustment() || (layer->mask && layer->mask->placement))
                        throw Failure{tr("Use the editor to transform groups, adjustment layers, or layers with independently placed masks.")};
                    const QJsonObject fields = args[QStringLiteral("transform")].toObject();
                    LayerTransform t = layer->transform;
                    if (fields.contains(QStringLiteral("x"))) t.origin.setX(number(fields, "x"));
                    if (fields.contains(QStringLiteral("y"))) t.origin.setY(number(fields, "y"));
                    if (fields.contains(QStringLiteral("width"))) t.size.setWidth(number(fields, "width"));
                    if (fields.contains(QStringLiteral("height"))) t.size.setHeight(number(fields, "height"));
                    if (fields.contains(QStringLiteral("rotation"))) t.rotation = number(fields, "rotation");
                    if (fields.contains(QStringLiteral("flip_x"))) t.flipX = fields[QStringLiteral("flip_x")].toBool();
                    if (fields.contains(QStringLiteral("flip_y"))) t.flipY = fields[QStringLiteral("flip_y")].toBool();
                    if (!t.isValid()) throw Failure{tr("Invalid layer transform.")};
                    moveLayer(updated, t);
                }
                session->edit(QStringLiteral("Edit Layer"), [&](Document& doc) {
                    if (Layer* target = doc.layer(id)) *target = updated;
                });
            }
        } else if (action == QLatin1String("add_adjustment")) {
            const auto kind = AdjustmentJson::kindNamed(args[QStringLiteral("kind")].toString());
            if (!kind || !isLayerable(*kind)) throw Failure{tr("Unknown adjustment. See adjustment_kinds in get_project.")};
            if (document.layers.size() >= 10'000) throw Failure{tr("The document has reached its layer limit.")};
            session->addAdjustmentLayer(*kind);
        } else if (action == QLatin1String("set_adjustment")) {
            const QUuid id = identifier(args, "layer_id");
            const Layer* layer = document.layer(id);
            const auto old = layer ? session->layerAdjustment(id) : std::nullopt;
            if (!old) throw Failure{tr("Select an adjustment layer and provide a settings object.")};
            const QJsonObject before = AdjustmentJson::encode(*old, layer->extra[QStringLiteral("adjustment")].toObject());
            const QJsonObject record = merged(before, args[QStringLiteral("settings")].toObject());
            const auto value = AdjustmentJson::decode(record);
            if (!value) throw Failure{tr("Invalid settings for this adjustment.")};
            if (value->kind != old->kind) throw Failure{tr("Invalid setting for \"kind\".")};
            const QJsonObject stored = AdjustmentJson::encode(*value, record);
            session->edit(QStringLiteral("Edit %1").arg(adjustmentName(old->kind)), [&](Document& doc) {
                if (Layer* target = doc.layer(id)) target->extra.insert(QStringLiteral("adjustment"), stored);
            });
        } else if (action == QLatin1String("set_selection")) {
            const QString mode = args[QStringLiteral("mode")].toString();
            if (mode == QLatin1String("all")) {
                session->selectAll();
            } else if (mode == QLatin1String("none")) {
                session->setSelection(std::nullopt, QStringLiteral("Deselect"));
            } else {
                const QRectF bounds(number(args, "x"), number(args, "y"), number(args, "width"), number(args, "height"));
                if (bounds.width() <= 0 || bounds.height() <= 0 || !QRectF(0, 0, document.width, document.height).intersects(bounds))
                    throw Failure{tr("The rectangle must overlap the canvas and have positive dimensions.")};
                Selection selection;
                selection.path.addRect(bounds);
                session->setSelection(selection, QStringLiteral("Select Rectangle"));
            }
        } else if (action == QLatin1String("invert_pixels")) {
            if (!session->activeLayer()) throw Failure{tr("Select a pixel layer first.")};
            session->invertPixels();
        } else if (action == QLatin1String("brush_stroke")) {
            QList<QPointF> points;
            const double diameter = number(args, "diameter");
            const QRectF reach = QRectF(0, 0, document.width, document.height).adjusted(-diameter, -diameter, diameter, diameter);
            for (const QJsonValue& sample : args[QStringLiteral("points")].toArray()) {
                const QPointF point(number(sample.toObject(), "x"), number(sample.toObject(), "y"));
                if (!reach.contains(point)) throw Failure{tr("Brush settings are out of range or a point is too far outside the canvas.")};
                points.append(point);
            }
            const Layer* active = session->activeLayer();
            if (!session->canPaint() || !active || Movie::link(*active) || points.isEmpty() || points.size() > 256)
                throw Failure{tr("Select a paintable layer or mask and provide between 1 and 256 brush points.")};
            BrushSettings brush = session->brushSettings();
            brush.diameter = diameter;
            brush.hardness = number(args, "hardness");
            brush.opacity = number(args, "opacity");
            brush.color = color(args);
            brush.smoothing = 0;
            brush.pressureSize = brush.pressureOpacity = false;
            if (const QString error = session->paintStrokeThrough(points, brush); !error.isEmpty()) throw Failure{error};
        } else if (action == QLatin1String("add_mask")) {
            session->addLayerMask(args[QStringLiteral("reveal")].toBool(true));
        } else if (action == QLatin1String("undo")) {
            if (!session->history().canUndo()) throw Failure{tr("There is nothing to undo.")};
            session->undo();
        } else if (action == QLatin1String("redo")) {
            if (!session->history().canRedo()) throw Failure{tr("There is nothing to redo.")};
            session->redo();
        } else if (action == QLatin1String("select_gif_frame")) {
            const Layer* gif = session->gifLayer();
            const int position = args[QStringLiteral("frame")].toInt();
            const QList<Gif::Frame> frames = gif ? Gif::frames(*gif) : QList<Gif::Frame>{};
            if (position < 1 || position > frames.size()) throw Failure{tr("Select a GIF layer and supply a valid one-based frame number.")};
            session->selectGifFrame(frames[position - 1].index);
        } else if (action == QLatin1String("set_gif_delay")) {
            if (!session->gifLayer()) throw Failure{tr("Select a GIF layer first.")};
            if (args[QStringLiteral("milliseconds")].isNull()) {
                session->setGifTiming(false, 0);
            } else {
                const double milliseconds = number(args, "milliseconds");
                if (milliseconds < 20 || milliseconds > 655350) throw Failure{tr("The delay must be between 20 and 655350 milliseconds.")};
                session->setGifTiming(true, milliseconds / 1000);
            }
        } else {
            throw Failure{tr("Unknown operation.")};
        }
        return project(w->current_);
    } catch (const std::invalid_argument& bad) {
        throw Failure{tr("Invalid %1.").arg(QString::fromLatin1(bad.what()))};
    }
}

} // namespace pe
