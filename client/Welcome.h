#pragma once

#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QVariantMap>
#include <memory>

// What this PC shows and offers while someone adds a device. A phone scans a picture. A new PC downloads ChubbyLight.exe from a page in its browser.
// Both get the invitation from the service.
class Welcome final : public QObject {
    Q_OBJECT
public:
    ~Welcome() override { close(); }
    // With what the service said about it.
    void open(const QJsonObject &told, bool phone);
    void close();
    // Puts these features of what is installed here into one file again. Without an invitation anyone may have it.
    static bool pack(const QString &mask, const QString &file, const QByteArray &invitation = {});

signals:
    // "picture" for a phone, "address" for a PC, or "failed".
    void ready(QVariantMap shown);
    // Where the page is that a new PC gets its program and features from.
    void served(int port);

private:
    QProcess page;
    std::shared_ptr<QTemporaryDir> folder;
};
