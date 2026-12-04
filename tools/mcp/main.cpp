// photoeditor-mcp: the MCP server an AI app starts, over stdin and stdout, to work in the editor (CompositorMCP/main.swift,
// from Compositor, MIT). It ships next to the editor's executable. Each tool call is checked against its schema here,
// then handed to the running editor over a local socket private to this account (opening the editor if need be), which
// answers on the same connection. Paths are checked here: a file to open or import must exist, and an export or copy
// goes only to a new path in an existing folder, never over anything.
//
//     photoeditor-mcp [--app path/to/editor] [--timeout seconds]

#include "automation/AutomationProtocol.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QThread>
#include <QUuid>

#include <cstdio>
#include <iostream>
#include <string>

using namespace pe;

namespace {

const QStringList protocols = {QStringLiteral("2025-11-25"), QStringLiteral("2025-06-18"), QStringLiteral("2025-03-26"),
                               QStringLiteral("2024-11-05")};

struct Problem {
    QString message;
};

struct Options {
    QString app;
    double timeout = 90;
};

QString clientName;

QString expanded(const QString& path) {
    if (path == QLatin1String("~") || path.startsWith(QLatin1String("~/")) || path.startsWith(QLatin1String("~\\")))
        return QDir::homePath() + path.mid(1);
    return path;
}

// The editor next to this program, or the one given.
QString editorPath(const Options& options) {
    if (!options.app.isEmpty()) return options.app;
    const QDir here(QCoreApplication::applicationDirPath());
#ifdef Q_OS_WIN
    return here.filePath(QStringLiteral(PE_APP_NAME ".exe"));
#else
    return here.filePath(QStringLiteral(PE_APP_NAME));
#endif
}

// A connection to the running editor, started if it isn't running yet.
void connectToEditor(QLocalSocket& socket, const Options& options) {
    socket.connectToServer(Automation::socketName());
    if (socket.waitForConnected(1000)) return;
    const QString app = editorPath(options);
    if (!QFileInfo(app).isExecutable() || !QProcess::startDetached(app, {}))
        throw Problem{QStringLiteral("Couldn’t start the editor at %1.").arg(QDir::toNativeSeparators(app))};
    QElapsedTimer waited;
    waited.start();
    while (waited.elapsed() < 30000) {
        socket.connectToServer(Automation::socketName());
        if (socket.waitForConnected(500)) return;
        QThread::msleep(250);
    }
    throw Problem{QStringLiteral("The editor didn’t start in time.")};
}

QJsonObject call(const Options& options, const QString& action, const QJsonObject& given) {
    const auto definition = Automation::tool(action);
    if (!definition) throw Problem{QStringLiteral("Unknown tool.")};
    if (const QString problem = Automation::validate(given, (*definition)[QStringLiteral("inputSchema")].toObject(), QStringLiteral("arguments"));
        !problem.isEmpty())
        throw Problem{problem};
    QJsonObject arguments = given;
    if (action == QLatin1String("open_project") || action == QLatin1String("import_media")) {
        const QFileInfo file(expanded(arguments[QStringLiteral("path")].toString()));
        if (!file.exists()) throw Problem{QStringLiteral("No file at %1.").arg(QDir::toNativeSeparators(file.absoluteFilePath()))};
        // A project is a folder; an import is one regular file.
        if (action == QLatin1String("import_media") && !file.isFile()) throw Problem{QStringLiteral("Import requires one regular file.")};
        arguments[QStringLiteral("path")] = file.canonicalFilePath();
    }
    if (action == QLatin1String("save_project_copy") || action == QLatin1String("export_png")) {
        const QFileInfo file(QDir::cleanPath(QDir(QDir::currentPath()).absoluteFilePath(expanded(arguments[QStringLiteral("path")].toString()))));
        const QString suffix = action == QLatin1String("save_project_copy") ? QStringLiteral("comp") : QStringLiteral("png");
        if (file.suffix().toLower() != suffix || !file.absoluteDir().exists())
            throw Problem{QStringLiteral("Choose a .%1 path inside an existing directory.").arg(suffix)};
        if (file.exists() || file.isSymLink()) throw Problem{QStringLiteral("The destination already exists. Choose a new path.")};
        arguments[QStringLiteral("path")] = file.absoluteFilePath();
    }

    QLocalSocket socket;
    connectToEditor(socket, options);
    QJsonObject request{{QStringLiteral("id"), QUuid::createUuid().toString(QUuid::WithoutBraces)},
                        {QStringLiteral("action"), action},
                        {QStringLiteral("arguments"), arguments},
                        {QStringLiteral("deadline"), double(QDateTime::currentSecsSinceEpoch()) + options.timeout}};
    if (!clientName.isEmpty()) request[QStringLiteral("client")] = clientName;
    const QByteArray line = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    if (line.size() > Automation::requestLimit) throw Problem{QStringLiteral("The request is too large.")};
    socket.write(line);
    socket.flush();
    QByteArray reply;
    QElapsedTimer waited;
    waited.start();
    while (!reply.contains('\n')) {
        if (waited.elapsed() > options.timeout * 1000 || socket.state() != QLocalSocket::ConnectedState) {
            if (socket.bytesAvailable()) {
                reply += socket.readAll();
                continue;
            }
            throw Problem{QStringLiteral("The editor didn’t respond. Check for an open dialog, and inspect the project "
                                         "before retrying an edit.")};
        }
        if (socket.waitForReadyRead(200)) reply += socket.readAll();
    }
    const QJsonObject answer = QJsonDocument::fromJson(reply.left(reply.indexOf('\n'))).object();
    if (answer.isEmpty()) throw Problem{QStringLiteral("The editor's reply couldn't be read.")};
    if (answer.contains(QStringLiteral("error"))) throw Problem{answer[QStringLiteral("error")].toString()};
    QJsonObject value = answer[QStringLiteral("result")].toObject();
    if (action == QLatin1String("preview")) {
        return {{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("image")},
                                                                   {QStringLiteral("mimeType"), QStringLiteral("image/png")},
                                                                   {QStringLiteral("data"), value[QStringLiteral("png")]}}}}};
    }
    const QString text = QString::fromUtf8(QJsonDocument(value).toJson(QJsonDocument::Compact));
    return {{QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), text}}}},
            {QStringLiteral("structuredContent"), value}};
}

QJsonObject error(const QJsonValue& id, int code, const char* message) {
    return {{QStringLiteral("id"), id}, {QStringLiteral("error"), QJsonObject{{QStringLiteral("code"), code}, {QStringLiteral("message"), QString::fromLatin1(message)}}}};
}

std::optional<QJsonObject> handle(const Options& options, const QJsonValue& message) {
    const QJsonObject request = message.toObject();
    if (!message.isObject() || request[QStringLiteral("jsonrpc")] != QJsonValue(QStringLiteral("2.0")) || !request[QStringLiteral("method")].isString())
        return error(QJsonValue::Null, -32600, "Invalid request");
    // A notification gets no answer.
    if (!request.contains(QStringLiteral("id"))) return std::nullopt;
    const QJsonValue id = request[QStringLiteral("id")];
    const QJsonValue paramsValue = request[QStringLiteral("params")];
    if (!paramsValue.isUndefined() && !paramsValue.isObject()) return error(id, -32602, "Invalid params");
    const QJsonObject params = paramsValue.toObject();
    const QString method = request[QStringLiteral("method")].toString();
    QJsonObject result;
    if (method == QLatin1String("initialize")) {
        clientName = params[QStringLiteral("clientInfo")].toObject()[QStringLiteral("name")].toString();
        const QString asked = params[QStringLiteral("protocolVersion")].toString();
        result = {{QStringLiteral("protocolVersion"), protocols.contains(asked) ? asked : protocols.first()},
                  {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("tools"), QJsonObject()}}},
                  {QStringLiteral("serverInfo"), QJsonObject{{QStringLiteral("name"), Automation::serverName()}, {QStringLiteral("version"), QStringLiteral("1.0.0")}}},
                  {QStringLiteral("instructions"), QStringLiteral("Start with list_projects. Tools that edit require the active project ID. "
                                                                  "Use preview to inspect the canvas and undo to reverse edits.")}};
    } else if (method == QLatin1String("ping")) {
    } else if (method == QLatin1String("tools/list")) {
        result = {{QStringLiteral("tools"), Automation::tools()}};
    } else if (method == QLatin1String("tools/call")) {
        try {
            if (!params[QStringLiteral("name")].isString()) throw Problem{QStringLiteral("Missing tool name.")};
            result = call(options, params[QStringLiteral("name")].toString(), params[QStringLiteral("arguments")].toObject());
        } catch (const Problem& problem) {
            result = {{QStringLiteral("isError"), true},
                      {QStringLiteral("content"), QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")}, {QStringLiteral("text"), problem.message}}}}};
        }
    } else {
        return error(id, -32601, "Method not found");
    }
    return QJsonObject{{QStringLiteral("id"), id}, {QStringLiteral("result"), result}};
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    Options options;
    const QStringList arguments = app.arguments();
    for (int i = 1; i + 1 < arguments.size(); ++i) {
        if (arguments[i] == QLatin1String("--app")) options.app = arguments[++i];
        else if (arguments[i] == QLatin1String("--timeout")) {
            bool ok = false;
            const double seconds = arguments[++i].toDouble(&ok);
            if (ok && seconds >= 5 && seconds <= 300) options.timeout = seconds;
        }
    }
    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        std::optional<QJsonObject> response;
        if (qsizetype(line.size()) > Automation::requestLimit) {
            response = error(QJsonValue::Null, -32600, "Request too large");
        } else {
            QJsonParseError parse;
            const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(line), &parse);
            if (parse.error != QJsonParseError::NoError) response = error(QJsonValue::Null, -32700, "Parse error");
            else response = handle(options, document.isObject() ? QJsonValue(document.object()) : QJsonValue(document.array()));
        }
        if (!response) continue;
        (*response)[QStringLiteral("jsonrpc")] = QStringLiteral("2.0");
        std::cout << QJsonDocument(*response).toJson(QJsonDocument::Compact).toStdString() << '\n' << std::flush;
    }
    return 0;
}
