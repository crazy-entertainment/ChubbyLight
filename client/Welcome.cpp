#include "Welcome.h"
#include "Common.h"
#include "../qrcodegen/qrcodegen.hpp"
#include <QBuffer>
#include <QDir>
#include <QFutureWatcher>
#include <QImage>
#include <QJsonArray>
#include <QtConcurrentRun>

// The app on the phone reads this. The PIN is part of it, so nobody has to type. Capital letters, digits and a few signs take less room in the
// picture than other text, which makes its squares larger. Our window is dark, and white would dazzle the camera until it blurs them.
static QString picture(const QJsonObject &told)
{
    QStringList parts{"CHUBBYLIGHT", told["id"].toString(), told["code"].toString(), QString::number(told["port"].toInt())};
    for (const auto &address : told["addresses"].toArray()) parts << address.toString();
    const auto code = qrcodegen::QrCode::encodeText(parts.join(':').toUtf8().constData(), qrcodegen::QrCode::Ecc::LOW);
    constexpr int border = 4;
    QImage image(code.getSize() + 2 * border, code.getSize() + 2 * border, QImage::Format_RGB32);
    image.fill(qRgb(200, 197, 222));
    for (int y = 0; y < code.getSize(); ++y)
        for (int x = 0; x < code.getSize(); ++x)
            if (code.getModule(x, y)) image.setPixel(x + border, y + border, qRgb(0, 0, 0));
    QByteArray bytes;
    QBuffer buffer(&bytes);
    image.save(&buffer, "PNG");
    return "data:image/png;base64," + QString::fromLatin1(bytes.toBase64());
}

bool Welcome::pack(const QString &mask, const QString &file, const QByteArray &invitation)
{
    QTemporaryDir temp;
    QStringList order{"--repack", mask, QDir::toNativeSeparators(file)};
    if (!invitation.isEmpty()) {
        QFile source(temp.filePath("household.bin"));
        if (!temp.isValid() || !source.open(QIODevice::NewOnly | QIODevice::WriteOnly) || source.write(invitation) != invitation.size() || !source.flush()) return false;
        source.close();
        order << QDir::toNativeSeparators(source.fileName());
    }
    QProcess child;
    child.start(chubby::runtime() + "/Runner.exe", order);
    return child.waitForFinished(120000) && child.exitStatus() == QProcess::NormalExit && !child.exitCode();
}

void Welcome::open(const QJsonObject &told, bool phone)
{
    close();
    const auto addresses = told["addresses"].toArray();
    if (addresses.isEmpty()) return emit ready({{"failed","network"}});
    if (phone) return emit ready({{"picture",picture(told)}});
    folder = std::make_shared<QTemporaryDir>();
    const auto file = folder->filePath("ChubbyLight.exe");
    auto watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this,watcher,told,file,mine=folder] {
        watcher->deleteLater();
        if (folder != mine) return;
        if (!watcher->result()) return emit ready({{"failed","file"}});
        connect(&page, &QProcess::readyReadStandardOutput, this, [this,told] {
            if (!page.canReadLine()) return;
            const auto port = page.readLine().trimmed();
            emit served(port.toInt());
            const auto suffix = port == "80" ? QString() : ":" + QString::fromLatin1(port);
            // Any address of this PC works from all its networks. The first one is in the network of the house.
            emit ready({{"address",told["addresses"].toArray().first().toString() + suffix}});
        });
        connect(&page, &QProcess::finished, this, [this] { emit ready({{"failed","page"}}); });
        connect(&page, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) emit ready({{"failed","page"}});
        });
        page.start(chubby::runtime() + "/ChubbyService.exe", {"offer", QDir::toNativeSeparators(file)});
    });
    // The folder lives until the file is written, even if nobody waits for it any more.
    // The program itself is small. What this PC has of the features lies beside it, and Setup over there takes what someone chose.
    watcher->setFuture(QtConcurrent::run([features=told["features"].toInt(),file,data=told["file"].toString().toUtf8(),keep=folder] {
        return pack("0", file, data) && (!features || pack(QString::number(features), keep->filePath("features.exe")));
    }));
}

void Welcome::close()
{
    page.disconnect(this);
    page.closeWriteChannel();
    if (page.state() != QProcess::NotRunning && !page.waitForFinished(2000)) {
        page.kill();
        page.waitForFinished();
    }
    folder.reset();
}
