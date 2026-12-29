#include "Setup.h"
#include "Common.h"
#include <QCloseEvent>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQuickItem>
#include <QRegularExpression>
#include <QSettings>
#include <windows.h>
#include <commdlg.h>

static QString invitationFile() { return chubby::runtime() + "/household.bin"; }

// What this file would do on this PC, from its service. Empty if that doesn't answer.
QByteArray Setup::ask()
{
    QByteArray answer;
    const QJsonObject question{{"op","inspect"},{"file",QDir::toNativeSeparators(invitationFile())}};
    if (execute(program() + "/ChubbyService.exe", {"run", home() + "/device"}, &answer, QJsonDocument(question).toJson(QJsonDocument::Compact) + '\n')) return {};
    return QJsonDocument::fromJson(answer).object()["purpose"].toString().toLatin1();
}

// The installed service only listens to one program at a time, and the launcher is closed after an installation.
bool Setup::tell(const QList<QJsonObject> &commands)
{
    if (commands.isEmpty()) return true;
    QByteArray lines, answer;
    for (const auto &command : commands) lines += QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n';
    if (execute(program() + "/ChubbyService.exe", {"run", home() + "/device"}, &answer, lines)) return false;
    const auto replies = answer.split('\n');
    return replies.size() == commands.size() && std::ranges::all_of(replies, [](const auto &reply) { return QJsonDocument::fromJson(reply).object()["ok"].toBool(); });
}

QString Setup::installHere(const QString &file, const QString &mask, bool activate)
{
    const auto root = home();
    if (!QDir().mkpath(root)) return Setup::tr("Can’t create the ChubbyLight folder.");
    if (isInstalled()) return Setup::tr("ChubbyLight is already installed. Open it from Start.");
    if (activate && execute(chubby::runtime() + "/ChubbyService.exe", {"activate", root + "/device", invitationFile()}))
        return Setup::tr("This file doesn’t match the Hive on this PC.");
    const auto result = installSystem(file, mask);
    if (result == 2) return Setup::tr("Windows needs your permission to install ChubbyLight. Try again and choose Yes.");
    return result ? Setup::tr("Can’t install ChubbyLight. Check the available space and try again.") : QString();
}

// Empty for a version that is too old to say.
QString Setup::version(const QString &program, const QStringList &question)
{
    QByteArray answer;
    const auto time = execute(program, question, &answer) ? 0 : built(answer);
    return time ? QDateTime::fromSecsSinceEpoch(time).toString(tr("d MMMM yyyy, hh:mm")) : QString();
}

// Whether the installed PC belongs to the Hive of this file. It may have been removed from it in the meantime, and the file lets it in again.
QString Setup::recognize()
{
    const auto purpose = ask();
    rejoining = purpose == "rejoin";
    return rejoining || purpose == "founder" || purpose == "member" ? QString()
        : tr("ChubbyLight is installed, but this PC belongs to another Hive. Open ChubbyLight, leave that Hive under My Hive, and open this file again.");
}

// The page that fits this file on this PC. Empty after a message if there is none.
QVariantMap Setup::look()
{
    const auto profile = home() + "/device";
    QByteArray result;
    int failed = 0;
    // One with features carries no invitation.
    const bool invites = QFileInfo::exists(invitationFile());
    if (!invites && !isInstalled() && !known()) {
        MessageBoxW(nullptr, L"This file brings features for PCs that have ChubbyLight. To add this PC, put the private ChubbyLight.exe of your Hive beside it and open that one.",
                    L"ChubbyLight isn’t installed here", MB_ICONINFORMATION);
        return {};
    }
    // An installed PC keeps its identity where only its service can read it. After an uninstallation it is still there. Then
    // the service can only be asked once it is installed again.
    if (isInstalled()) {
        if (!invites) result = "change";
        else result = ask();
        // A member that opens the file of its Hive again wants what is in it. There is also no answer while the launcher is open.
        if (result.isEmpty() || result == "member" || result == "founder") result = "update";
    }
    else if (known()) result = "founder";
    else failed = execute(chubby::runtime() + "/ChubbyService.exe", {"inspect", profile, invitationFile()}, &result);
    if (result == "member") result = "join";
    if (failed || (result != "founder" && result != "join" && result != "rejoin" && result != "update" && result != "change" && !result.startsWith("join "))) {
        MessageBoxW(nullptr, L"Check the private file and close any running copy of ChubbyLight.",
                    L"Can’t open this installer", MB_ICONERROR);
        return {};
    }
    const auto mode = QString::fromLatin1(result).section(' ',0,0);
    rejoining = mode == "rejoin";
    // Reopening the same invitation retries the same key. An abandoned join never claims this PC.
    joinDirectory = result.startsWith("join ") ? home() + "/joining-" + QString::fromLatin1(result.mid(5)) : profile;
    QVariantMap page{{"mode",mode}, {"returning",known()}};
    if (isInstalled()) {
        const int now = installedFeatures();
        page["before"] = now;
        page["selection"] = change.contains("features") ? change["features"].toInt() : now;
        page["decided"] = change.contains("features");
        page["customizing"] = mode == "change" && !change.contains("features");
        if (mode == "update" || mode == "change") {
            QByteArray here, brought;
            const bool known = !execute(program() + "/Runner.exe", {"--check-features"}, &here) && !execute(source, {"--verify", selection, source}, &brought);
            page["installedVersion"] = version(program() + "/Runner.exe", {"--check-features"});
            page["newVersion"] = version(source, {"--verify", selection, source});
            // Nobody gets an older version by opening an old copy of the private file.
            if (mode == "update" && known && built(brought) < built(here)) page["mode"] = "newer";
        }
    }
    return page;
}

// Another PC offers a file without an invitation for download. It only names that PC, which hands the invitation over if someone there says yes.
// See service/welcome.h. Empty for a private file.
static QString offeredBy()
{
    QFile file(invitationFile());
    const auto parcel = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
    return parcel.contains("welcome") ? parcel["name"].toString() : QString();
}

QString Setup::mode() const { return rootObject()->property("mode").toString(); }

Setup::Setup(const QString &file, const QString &mask)
    : source(file), selection(mask), change(QJsonDocument::fromJson(qgetenv("CHUBBYLIGHT_CHANGE")).object()), components(file)
{
    // Whatever this starts later has nothing to do with it.
    qunsetenv("CHUBBYLIGHT_CHANGE");
    if (!begin()) return;
    const auto host = offeredBy();
    auto page = host.isEmpty() ? look() : QVariantMap{{"mode","welcome"},{"host",host},{"origin",host},{"present",isInstalled()}};
    if (page.isEmpty()) return;
    const auto features = catalog();
    int recommended = 0;
    for (const auto &feature : features) if (feature.toMap()["recommended"].toBool()) recommended |= feature.toMap()["bit"].toInt();
    page["features"] = features;
    if (!page.contains("selection")) page["selection"] = recommended;
    useSources();
    // What is already on this PC, in the same version.
    const auto own = Components::describe(source, source);
    int available = own["features"].toInt();
    auto others = Components::beside(source) << qEnvironmentVariable("CHUBBYLIGHT_FEATURES");
    if (isInstalled()) others << program() + "/Runner.exe";
    for (const auto &other : others) {
        if (other.isEmpty()) continue;
        const auto found = Components::describe(source, other);
        // A newer one brings everything of itself. What it lacks would have to come from somewhere else.
        if (found["list"] == own["list"] || found["built"].toLongLong() > own["built"].toLongLong()) available |= found["features"].toInt();
    }
    page["available"] = available;
    if (!load("Setup", page)) return;
    connect(rootObject(), SIGNAL(install()), this, SLOT(install()));
    connect(rootObject(), SIGNAL(submitCredential(QString)), this, SLOT(submitCredential(QString)));
    connect(rootObject(), SIGNAL(cancelEnrollment()), this, SLOT(cancelEnrollment()));
    connect(rootObject(), SIGNAL(joinLater()), this, SLOT(joinLater()));
    connect(rootObject(), SIGNAL(fileRequested()), this, SLOT(chooseFile()));
    connect(&components, &Components::progress, this, [this](qint64 done, qint64 all) {
        rootObject()->setProperty("progress", all ? double(done) / double(all) : 0);
    });
    connect(&components, &Components::finished, this, [this](const QVariantMap &problem) {
        rootObject()->setProperty("collecting",false);
        if (!problem.isEmpty()) return void(rootObject()->setProperty("problem",problem));
        assembled = components.result();
        proceed();
    });
    connect(&asking, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        // From here on it is the private file of the Hive. What that means for this PC takes a moment to find out, so this page stays until then.
        const auto page = code == 10 && status == QProcess::NormalExit ? look() : QVariantMap();
        rootObject()->setProperty("knocking",false);
        if (status != QProcess::NormalExit) return;  // Cancelled.
        const auto host = rootObject()->property("host").toString();
        if (code != 10) {
            rootObject()->setProperty("errorText", code == 11 ? tr("%1 said no.").arg(host)
                : code == 12 ? tr("%1 isn’t waiting for a new PC any more. Choose “Add device” there again.").arg(host)
                : tr("Can’t reach %1. Keep “Add device” open there, and both PCs in the same network.").arg(host));
            return;
        }
        if (page.isEmpty()) return void(close());
        // It offers its features beside the program, as long as someone there keeps that page open.
        if (const auto address = QString::fromUtf8(asking.readAllStandardOutput()).trimmed(); !address.isEmpty()) components.add(address + "features.exe");
        for (auto item = page.cbegin(); item != page.cend(); ++item) rootObject()->setProperty(item.key().toUtf8(),item.value());
        // Whoever has just asked to join doesn't want to be asked again.
        if (page["mode"] == "join" || page["mode"] == "founder") install();
    });
    connect(&asking, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        rootObject()->setProperty("knocking",false);
        rootObject()->setProperty("errorText",tr("Couldn’t start setup. Open the installer again."));
    });
    connect(&poll, &QTimer::timeout, this, [this] {
        if (!enrollment.bytesToWrite()) enrollment.write("{\"op\":\"status\"}\n");
    });
    connect(&enrollment, &QProcess::readyReadStandardOutput, this, &Setup::readEnrollment);
    connect(&enrollment, &QProcess::finished, this, [this] {
        poll.stop();
        rootObject()->setProperty("enrolling",false);
        rootObject()->setProperty("busy",false);
        if (later || (approved && !enrollment.exitCode() && enrollment.exitStatus() == QProcess::NormalExit)) finishInstall();
        else rootObject()->setProperty("errorText",joinError);
    });
    connect(rootObject(), SIGNAL(closeRequested()), this, SLOT(finish()));
    connect(rootObject(), SIGNAL(folderRequested()), this, SLOT(showFolder()));
}

// First what is on this PC, then the PC that adds this one, and our releases last.
void Setup::useSources()
{
    components.add(qEnvironmentVariable("CHUBBYLIGHT_FEATURES"));
    if (isInstalled()) components.add(program() + "/Runner.exe");
    for (const auto &file : Components::beside(source)) components.add(file);
}

void Setup::chooseFile()
{
    const auto file = chooseInput(this);
    if (file.isEmpty()) return;
    const auto found = Components::describe(source, file);
    const auto lacks = rootObject()->property("problem").toMap()["missing"].toInt();
    if (found.isEmpty() || !(found["features"].toInt() & lacks))
        return void(rootObject()->setProperty("errorText", found.isEmpty() ? tr("This isn’t a file from ChubbyLight, or it is damaged.") : tr("This file doesn’t have what is missing.")));
    components.add(file);
    rootObject()->setProperty("problem",QVariant());
    install();
}

void Setup::install()
{
    const auto root = rootObject();
    if (root->property("busy").toBool()) return;
    root->setProperty("errorText",QString());
    if (mode() == "welcome") return knock();
    // An installed PC that comes back to its Hive keeps the program it has.
    if (rejoining && isInstalled()) return startEnrollment();
    selection = root->property("selection").toString();
    for (const auto &address : Components::releases(Components::describe(source, source)["list"].toString())) components.add(address);
    root->setProperty("progress",-1.0);
    root->setProperty("collecting",true);
    components.collect(selection.toInt());
}

// Everything that belongs on this PC is in one file now.
void Setup::proceed()
{
    if (mode() == "update" || mode() == "change") return applyChange();
    if (rejoining) {
        // The new key goes straight to where the service keeps it.
        run([file=assembled,mask=selection] { return installHere(file,mask,false); }, [this] { startEnrollment(); });
        return;
    }
    if (!known() && chooseRule(joinDirectory).isEmpty()) return void(rootObject()->setProperty("errorText",tr("Can’t save who may connect to this PC. Check the available space and try again.")));
    if (mode() == "join") startEnrollment();
    else finishInstall();
}

// It is saved before anyone in the Hive hears of this PC.
QByteArray Setup::chooseRule(const QString &directory)
{
    QByteArray id;
    const QJsonObject choice{{"rule",rootObject()->property("rule").toString()}, {"password",rootObject()->property("rulePassword").toString()},
                             {"previews",rootObject()->property("previews").toString()}};
    return execute(chubby::runtime() + "/ChubbyService.exe", {"choose",directory}, &id, QJsonDocument(choice).toJson(QJsonDocument::Compact) + '\n') ? QByteArray() : id;
}

// The same for a PC whose service already keeps its rules.
QList<QJsonObject> Setup::accessOrders() const
{
    const auto root = rootObject();
    if (!root->property("hostIsNew").toBool()) return {};
    return {{{"op","setRule"},{"id",""},{"rule",root->property("rule").toString()},{"password",root->property("rulePassword").toString()}},
            {{"op","previewMode"},{"mode",root->property("previews").toString()}}};
}

void Setup::applyChange()
{
    updating = true;
    const auto root = rootObject();
    const int before = root->property("before").toInt(), after = selection.toInt();
    auto orders = accessOrders();
    const auto forgotten = change["forget"].toObject();
    for (auto item = forgotten.begin(); item != forgotten.end(); ++item) orders << QJsonObject{{"op","forgetFeature"},{"feature",item.key()}};
    QStringList leaving;
    for (const auto &feature : catalog()) if (before & ~after & feature.toMap()["bit"].toInt()) leaving << feature.toMap()["name"].toString();
    // The service takes back what others could do with a feature as soon as it starts without it. That must not wait for the launcher.
    if (orders.isEmpty() && !leaving.isEmpty()) orders << QJsonObject{{"op","status"}};
    run([this,file=assembled,mask=selection,orders,leaving,forgotten]() -> QString {
        // A feature can have something left to put back at the next sign-in. By then it would be gone.
        QSettings next(R"(HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\RunOnce)", QSettings::NativeFormat);
        for (const auto &key : next.childKeys()) for (const auto &name : leaving) {
            const auto path = program() + "/features/" + name + ".exe", order = next.value(key).toString();
            if (QDir::fromNativeSeparators(order).startsWith("\"" + path + "\"", Qt::CaseInsensitive) &&
                !execute(path, QProcess::splitCommand(order).mid(1), nullptr, {}, nullptr, 15000)) next.remove(key);
        }
        const auto failure = update(file,mask);
        if (!failure.isEmpty()) return failure;
        QSettings prefs(home() + "/preferences.ini", QSettings::IniFormat);
        for (const auto &keys : forgotten) for (const auto &key : keys.toArray()) prefs.remove(key.toString());
        if (!tell(orders)) return tr("The features are installed, but their settings couldn’t be saved. Check them in Settings.");
        // The launcher may have kept the service from answering before.
        return QFileInfo::exists(invitationFile()) ? recognize() : QString();
    }, [this] {
        createShortcut();
        if (!rejoining) return void(rootObject()->setProperty("installed",true));
        rootObject()->setProperty("mode","rejoin");
        startEnrollment();
    });
}

void Setup::finishInstall()
{
    const auto profile = home() + "/device";
    if (!joinDirectory.isEmpty() && joinDirectory != profile) {
        if (!QDir().rename(joinDirectory, profile)) {
            rootObject()->setProperty("errorText",tr("Close other setup windows and open the same file again."));
            return;
        }
        joinDirectory = profile;
    }
    const auto done = [this] {
        rootObject()->setProperty("missingShortcut", !createShortcut());
        rootObject()->setProperty("installed",true);
    };
    if (rejoining) return done();
    rootObject()->setProperty("pending",later);
    run([this,file=assembled,mask=selection,orders=accessOrders()] {
        const bool again = known();
        const auto failure = installHere(file,mask,!again);
        if (!again || !failure.isEmpty()) return failure;
        tell(orders);  // If that fails, it asks each time.
        return QFileInfo::exists(invitationFile()) ? recognize() : QString();
    }, [this, done] {
        if (rejoining) startEnrollment();
        else done();
    });
}

void Setup::knock()
{
    if (asking.state() != QProcess::NotRunning) return;
    rootObject()->setProperty("errorText",QString());
    rootObject()->setProperty("knocking",true);
    asking.setWorkingDirectory(chubby::runtime());
    // The other PC shows the beginning of the key that this one joins with. Only its service knows the key itself.
    QFile file(invitationFile());
    const auto root = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object()["root"].toString() : QString();
    file.close();
    static const QRegularExpression id("^[0-9A-F]{64}$");  // It names a folder, and anyone in this network could have written it.
    const auto own = id.match(root).hasMatch() ? chooseRule(home() + "/joining-" + root) : QByteArray();
    if (own.isEmpty()) {
        rootObject()->setProperty("knocking",false);
        rootObject()->setProperty("errorText",tr("Couldn’t start setup. Download ChubbyLight again."));
        return;
    }
    rootObject()->setProperty("deviceCode",QString::fromLatin1(own.left(8)));
    asking.start(chubby::runtime() + "/ChubbyService.exe", {"fetch", QDir::toNativeSeparators(invitationFile()), QDir::toNativeSeparators(home())});
}

void Setup::startEnrollment()
{
    if (enrollment.state() != QProcess::NotRunning) return;
    if (!rejoining && isInstalled()) {
        rootObject()->setProperty("errorText",tr("ChubbyLight is already installed. Open it from Start."));
        return;
    }
    approved = later = false;
    joinError = tr("Check your network and invitation, then try again.");
    attempt.clear();
    challenge.clear();
    auto root = rootObject();
    root->setProperty("errorText",QString());
    root->setProperty("credentialRejected",false);
    root->setProperty("joinChallenge",QString());
    root->setProperty("sponsorName",QString());
    root->setProperty("offline",false);
    root->setProperty("enrolling",true);
    const auto file = invitationFile();
    const auto folder = rejoining ? program() : chubby::runtime();
    enrollment.setWorkingDirectory(folder);
    enrollment.start(folder + "/ChubbyService.exe", rejoining ? QStringList{"run",joinDirectory} : QStringList{"enroll",joinDirectory,file});
    if (rejoining) {
        const QJsonObject request{{"op","enroll"},{"file",QDir::toNativeSeparators(file)}};
        enrollment.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    }
    if (!enrollment.waitForStarted()) {
        root->setProperty("enrolling",false);
        root->setProperty("errorText",joinError);
        return;
    }
    poll.start(500);
}

void Setup::readEnrollment()
{
    while (enrollment.canReadLine()) {
        auto state = QJsonDocument::fromJson(enrollment.readLine()).object();
        if (approved || !rootObject()->property("enrolling").toBool() || state["stale"].toBool()) continue;
        if (state["admitted"].toBool() && rejoining) {
            if (poll.isActive()) {
                poll.stop();
                rootObject()->setProperty("busy",true);
                enrollment.write("{\"op\":\"confirmRejoin\"}\n");
            }
            continue;
        }
        if (state["active"].toBool() || !state["ok"].toBool() || state["retryJoin"].toBool()) {
            approved = state["active"].toBool() && state["ok"].toBool();
            if (state["error"] == "limited") joinError = tr("Too many attempts. Wait a minute and try again.");
            else if (state["retryJoin"].toBool()) joinError = tr("Joining wasn’t approved. Check your invitation and try again.");
            poll.stop();
            rootObject()->setProperty("busy",true);
            enrollment.closeWriteChannel();
            continue;
        }
        if (!state.contains("challenge")) continue;
        rootObject()->setProperty("offline",state["offline"].toBool());
        challenge = state["challenge"].toString();
        attempt = state["attempt"].toString();
        rootObject()->setProperty("deviceCode",state["id"].toString().left(8));
        rootObject()->setProperty("joinChallenge",challenge);
        rootObject()->setProperty("sponsorName",state["joining"].toString());
        rootObject()->setProperty("credentialRejected",state["credentialRejected"].toBool());
    }
}

void Setup::submitCredential(QString value)
{
    if (attempt.isEmpty() || !poll.isActive()) return;
    const QJsonObject command{{"op","credential"},{"attempt",attempt},{"challenge",challenge},{"value",value}};
    enrollment.write(QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n');
}

// None of the PCs that could let this one in is there. The installed program keeps asking.
void Setup::joinLater()
{
    if (!poll.isActive() || rejoining) return;
    later = true;
    cancelEnrollment();
}

void Setup::cancelEnrollment()
{
    if (rootObject()->property("collecting").toBool()) {
        components.cancel();
        rootObject()->setProperty("collecting",false);
        return;
    }
    if (asking.state() != QProcess::NotRunning) return asking.kill();
    if (!poll.isActive()) return;
    poll.stop();
    joinError.clear();
    rootObject()->setProperty("enrolling",false);
    rootObject()->setProperty("busy",true);
    enrollment.closeWriteChannel();
}

void Setup::showFolder()
{
    const auto dir = program() + "/client";
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(dir))) {
        const auto message = tr("Open ChubbyLight.exe in %1.").arg(QDir::toNativeSeparators(dir));
        MessageBoxW(nullptr, qUtf16Printable(message), L"ChubbyLight", MB_ICONWARNING);
    }
}

void Setup::finish()
{
    // An update closes the launcher, whatever comes of it.
    if (rootObject()->property("installed").toBool() || updating || mode() == "newer") {
        const auto dir = program() + "/client";
        if (!QProcess::startDetached(dir + "/ChubbyLight.exe", {}, dir)) {
            showFolder();
        }
    }
    close();
}

void Setup::closeEvent(QCloseEvent *event)
{
    if (poll.isActive() || asking.state() != QProcess::NotRunning || rootObject()->property("collecting").toBool()) {
        cancelEnrollment();
        event->ignore();
    } else if (rootObject()->property("busy").toBool()) event->ignore();
    else QQuickView::closeEvent(event);
}
