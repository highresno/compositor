#pragma once

#include <QJsonObject>
#include <QObject>
#include <QPointer>

#include <functional>

class QLocalServer;
class QLocalSocket;

namespace pe {

class MainWindow;

// The editor's side of MCP (EditorAutomation.swift, from Compositor, MIT; docs/mcp.md): `photoeditor-mcp` hands it each
// tool call over a local socket only this account can reach, and it works in the window the person sees, in each
// project's normal undo history. One request at a time; a new kind of request asks for Allow MCP control first.
class EditorAutomation : public QObject {
    Q_OBJECT
public:
    explicit EditorAutomation(MainWindow* window);
    // Listens unless another copy of the editor already does.
    bool listen();
    bool isListening() const;

    using Reply = std::function<void(const QJsonObject& answer)>;
    // A request as the companion sends it ({id, action, arguments, deadline, client}); the answer is {result} or
    // {error}, given once, possibly later (a command that opens a dialog answers once it's up).
    void handle(const QJsonObject& request, const Reply& reply);
    // For tests: answers the Allow MCP control question instead of asking.
    std::function<bool()> askHook_;

private:
    struct Failure {
        QString message;
    };
    void accept();
    void authorize();
    QJsonObject perform(const QString& action, const QJsonObject& args, const Reply& later, bool& answered);
    QJsonObject project(const void* page) const;
    QJsonObject layerInfo(const struct Layer& layer) const;
    bool busy() const;

    MainWindow* window_;
    QLocalServer* server_ = nullptr;
    bool handling_ = false;
};

} // namespace pe
