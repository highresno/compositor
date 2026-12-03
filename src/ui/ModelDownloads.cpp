#include "ui/ModelDownloads.h"

#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>

namespace pe {

ModelDownloads::ModelDownloads(QObject* parent) : QObject(parent), network_(new QNetworkAccessManager(this)) {}

void ModelDownloads::ensure(ml::Model model) {
    if (!ml::isAvailable() || ml::isInstalled(model) || active_.contains(int(model))) return;
    if (!QDir().mkpath(ml::modelDirectory())) {
        emit finished(model, tr("Can't create the models folder %1").arg(QDir::toNativeSeparators(ml::modelDirectory())));
        return;
    }
    auto* file = new QSaveFile(ml::modelPath(model), this);
    if (!file->open(QIODevice::WriteOnly)) {
        const QString error = file->errorString();
        delete file;
        emit finished(model, error);
        return;
    }
    active_.insert(int(model));
    QNetworkRequest request(ml::downloadUrl(model));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply* reply = network_->get(request);
    connect(reply, &QNetworkReply::readyRead, this, [reply, file] { file->write(reply->readAll()); });
    connect(reply, &QNetworkReply::downloadProgress, this, [this, model](qint64 received, qint64 total) {
        emit progress(model, received, total > 0 ? total : ml::approximateSize(model));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, file, model] {
        reply->deleteLater();
        file->write(reply->readAll());
        QString error;
        if (reply->error() != QNetworkReply::NoError) error = reply->errorString();
        if (error.isEmpty() && !file->commit()) error = file->errorString();
        if (!error.isEmpty()) file->cancelWriting();
        file->deleteLater();
        active_.remove(int(model));
        emit finished(model, error);
    });
}

} // namespace pe
