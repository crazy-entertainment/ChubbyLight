#include "Components.h"
#include <QDir>
#include <QFileInfo>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <algorithm>
#include <io.h>
#include <windows.h>
#include <winioctl.h>

// The end of a file says what is in it. The list of a version takes about 20 KB.
constexpr qint64 tail = 256 * 1024;

Components::Components(const QString &program, const QString &place) : runner(program), folder(place + "/parts-XXXXXX") {}

QStringList Components::releases(const QString &list)
{
    // Tests have a server of their own. It can't give anything that isn't signed by us either.
    auto base = qEnvironmentVariable("CHUBBYLIGHT_RELEASES");
    if (base.isEmpty()) base = "https://github.com/crazy-entertainment/ChubbyLight/releases";
    const QString name = "/ChubbyLightSetup.exe";
    QStringList all;
    if (!list.isEmpty()) all << base + "/download/build-" + list.left(16) + name;
    return all << base + "/latest/download" + name;
}

QVariantMap Components::describe(const QString &runner, const QString &file)
{
    QProcess child;
    child.start(runner, {"--ranges", "0", "0", QDir::toNativeSeparators(file)});
    if (!child.waitForFinished(30000) || child.exitStatus() != QProcess::NormalExit || child.exitCode()) return {};
    const auto words = QString::fromLatin1(child.readAllStandardOutput()).section('\n', 0, 0).mid(1).simplified().split(' ');
    if (words.size() != 3) return {};
    return {{"list",words[0]}, {"features",words[1].toInt()}, {"built",words[2].toLongLong()}};
}

QStringList Components::beside(const QString &file)
{
    const QFileInfo own(file);
    QStringList found;
    for (const auto &other : own.dir().entryInfoList({"ChubbyLight*.exe"}, QDir::Files, QDir::Time))
        if (other != own && found.size() < 8) found << other.absoluteFilePath();
    return found;
}

void Components::add(const QString &source)
{
    if (source.isEmpty()) return;
    const bool remote = source.startsWith("http://") || source.startsWith("https://");
    const auto name = remote ? source : QDir::toNativeSeparators(source);
    if (auto &known = remote ? addresses : files; !known.contains(name)) known << name;
}

void Components::collect(int features, const QString &list)
{
    cancel();
    mask = features;
    version = list;
    offline = false;
    done = all = 0;
    asked = 0;
    assemble();
}

void Components::cancel()
{
    if (auto old = std::exchange(reply, nullptr)) old->abort();
    if (auto old = std::exchange(child, nullptr)) {
        old->kill();
        old->deleteLater();
    }
    part.reset();
}

void Components::ask(const QStringList &question, std::function<void(int, const QString &)> next)
{
    child = new QProcess(this);
    const auto over = [this, next, mine = child](int code) {
        if (child != mine) return;
        child = nullptr;
        mine->deleteLater();
        next(code, QString::fromLatin1(mine->readAllStandardOutput()));
    };
    connect(child, &QProcess::finished, this, [over](int code, QProcess::ExitStatus status) { over(status == QProcess::NormalExit ? code : -1); });
    connect(child, &QProcess::errorOccurred, this, [over](QProcess::ProcessError error) { if (error == QProcess::FailedToStart) over(-1); });
    child->start(runner, question);
}

void Components::assemble()
{
    // Always another name. One that was cancelled can hold its file for a moment.
    output = folder.filePath(QString("ChubbyLight-%1.exe").arg(++written));
    ask(QStringList{"--assemble", QString::number(mask), version, QDir::toNativeSeparators(output)} + files, [this](int code, const QString &said) {
        if (!code) return emit finished({});
        if (code != 4) return emit finished({{"broken",true}});
        // The highest bit stands for the base.
        missing = int(said.section('-', 1).section('\n', 0, 0).toUInt() & 0x7fffffff);
        download();
    });
}

void Components::skip()
{
    reply = nullptr;
    part.reset();
    download();
}

void Components::download()
{
    if (asked == addresses.size()) return emit finished({{"missing",missing}, {"offline",offline}});
    address = addresses[asked++];
    part = std::make_unique<QFile>(folder.filePath(QString("part-%1.exe").arg(++written)));
    if (!part->open(QIODevice::ReadWrite | QIODevice::Truncate)) return emit finished({{"broken",true}});
    // Most of it stays empty, and Windows doesn't have to fill that.
    DWORD count = 0;
    DeviceIoControl(reinterpret_cast<HANDLE>(_get_osfhandle(part->handle())), FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &count, nullptr);
    size = all = 0;
    again = false;
    // GitHub only gives the end of a file to someone who knows how long it is. The first byte says that.
    get(0, 1, [this] { const auto count = qMin(tail, size); get(size - count, count, [this] {
        // Which bytes these features are in this file. Runner.exe doesn't read what someone can still write to.
        part->close();
        // A newer version has nothing in common with what is here.
        const auto every = version == "any" ? mask : missing;
        ask({"--ranges", QString::number(missing), QString::number(every), QDir::toNativeSeparators(part->fileName())}, [this](int code, const QString &said) {
            wanted.clear();
            const auto lines = said.split('\n', Qt::SkipEmptyParts);
            if (code || lines.size() < 2 || (version != "any" && !lines[0].startsWith('=' + version + ' ')) || !part->open(QIODevice::ReadWrite)) return skip();
            for (const auto &line : lines.mid(1)) {
                const qint64 start = line.section(' ', 0, 0).toLongLong(), count = line.section(' ', 1).toLongLong();
                if (!wanted.isEmpty() && wanted.last().first + wanted.last().second == start) wanted.last().second += count;
                else if (count) wanted.append({start, count});
            }
            all = done;
            for (const auto &[start, count] : wanted) all += count;
            fetchParts();
        });
    }); });
}

void Components::fetchParts()
{
    if (wanted.isEmpty()) {
        const auto name = QDir::toNativeSeparators(part->fileName());
        part.reset();
        files << name;
        return assemble();
    }
    const auto [start, count] = wanted.takeFirst();
    get(start, count, [this] { fetchParts(); });
}

// Every answer has to be about the same file and as long as it says.
void Components::get(qint64 start, qint64 count, std::function<void()> next)
{
    QNetworkRequest request{QUrl(address)};
    request.setRawHeader("Range", "bytes=" + QByteArray::number(start) + "-" + QByteArray::number(start + count - 1));
    request.setRawHeader("Accept-Encoding", "identity");
    request.setHeader(QNetworkRequest::UserAgentHeader, "ChubbyLight");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(20000);
    const auto got = reply = network.get(request);
    struct Progress { qint64 at = -1, left = 0; };
    const auto now = std::make_shared<Progress>();
    const auto take = [this, got, now, start, count] {
        if (now->at < 0) {
            static const QRegularExpression form("^bytes (\\d+)-(\\d+)/(\\d+)$");
            const auto range = form.match(QString::fromLatin1(got->rawHeader("Content-Range")));
            const auto status = got->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status == 206 && range.hasMatch()) {
                const qint64 first = range.captured(1).toLongLong(), last = range.captured(2).toLongLong(), total = range.captured(3).toLongLong();
                if ((size && total != size) || total > 2'000'000'000 || last >= total || first != start || last != start + count - 1) return got->abort();
                size = total;
                now->at = first;
                now->left = last - first + 1;
                if (!part->resize(size)) return got->abort();
            } else return got->abort();  // Without parts it would be everything, whatever was chosen.
        }
        const auto data = got->readAll();
        if (data.size() > now->left || !part->seek(now->at) || part->write(data) != data.size()) return got->abort();
        now->at += data.size();
        now->left -= data.size();
        if (all) {  // Not while it reads what is in the file.
            done += data.size();
            emit progress(done, all);
        }
    };
    connect(got, &QNetworkReply::readyRead, this, take);
    connect(got, &QNetworkReply::finished, this, [this, got, now, start, count, next] {
        got->deleteLater();
        if (reply != got) return;  // Cancelled.
        reply = nullptr;
        if (got->error() == QNetworkReply::NoError && !now->left && now->at >= 0) {
            again = false;
            return next();
        }
        const auto status = got->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        // A busy line can lose a connection. Once is no reason to give up.
        if (!status && !std::exchange(again, true)) return get(start, count, next);
        // It answered, but has no such file.
        if (status < 400) offline = true;
        skip();
    });
}
