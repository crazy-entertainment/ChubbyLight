#pragma once

#include <QDir>
#include <QFile>
#include <QNetworkAccessManager>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantMap>
#include <functional>
#include <memory>

class QNetworkReply;
class QProcess;

// Puts the features that someone chose into one file to install. They can come from the program that asks, from files with features, or as a download from
// the PC that adds this one and from our releases. Only what is missing gets downloaded. Nothing here decides whether something is good: Runner.exe
// checks our signature on every part when it puts them together, and once more when they get installed.
class Components final : public QObject {
    Q_OBJECT
public:
    // Runner.exe of the version that asks, or the private file it came in. The parts go into a folder of their own in this one.
    explicit Components(const QString &runner, const QString &place = QDir::tempPath());
    // A file with features or the address of one. The first ones are asked first.
    void add(const QString &source);
    // Where a version and the newest one can be downloaded.
    static QStringList releases(const QString &list);
    // What a file has to offer: "list", "features" and "built". Empty if it isn't one of ours.
    static QVariantMap describe(const QString &runner, const QString &file);
    // Files with features beside another one.
    static QStringList beside(const QString &file);

    // Of the version with this list. "any" is the one that asks, or a newer one that has everything.
    void collect(int mask, const QString &list = "any");
    void cancel();
    const QString &result() const { return output; }

signals:
    void progress(qint64 done, qint64 all);
    // Empty once "result" is there. Otherwise "missing" says which features, and "offline" whether a source didn't answer.
    void finished(QVariantMap problem);

private:
    // Asks Runner.exe. Nothing comes of it once this is cancelled. The code is -1 if it couldn't answer.
    void ask(const QStringList &question, std::function<void(int code, const QString &said)> next);
    void assemble();
    void download();
    void fetchParts();
    void get(qint64 start, qint64 count, std::function<void()> next);
    void skip();
    QString runner, output, address, version;
    QStringList files, addresses;
    QTemporaryDir folder;
    QNetworkAccessManager network;
    QNetworkReply *reply = nullptr;
    QProcess *child = nullptr;
    std::unique_ptr<QFile> part;
    QList<std::pair<qint64, qint64>> wanted;
    qint64 all = 0, done = 0, size = 0;
    int mask = 0, missing = 0, asked = 0, written = 0;
    bool offline = false, again = false;
};
