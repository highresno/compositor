#pragma once

#include "ml/Models.h"

#include <QObject>
#include <QSet>

class QNetworkAccessManager;
class QNetworkReply;

namespace pe {

// Fetches the subject and depth models the first time a filter wants them (DepthModel.prepare in the original), into
// the models folder: into a part file first, which takes the model's name only once it's all here.
class ModelDownloads : public QObject {
    Q_OBJECT
public:
    explicit ModelDownloads(QObject* parent = nullptr);
    // Starts fetching `model` unless it's here, already coming, or this build can't run it.
    void ensure(ml::Model model);
    bool isDownloading(ml::Model model) const { return active_.contains(int(model)); }

signals:
    void progress(ml::Model model, qint64 received, qint64 total);
    // `error` is empty when it arrived.
    void finished(ml::Model model, const QString& error);

private:
    QNetworkAccessManager* network_;
    QSet<int> active_;
};

} // namespace pe
