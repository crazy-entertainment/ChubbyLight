#include "SetupWindow.h"
#include "Common.h"
#include <QCloseEvent>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QJSValue>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QQuickItem>
#include <QTemporaryDir>
#include <windows.h>

class Prepare final : public SetupWindow {
    Q_OBJECT
public:
    explicit Prepare(const QString &file, bool checkOnly = false) : source(file)
    {
        if (!checkOnly && !begin()) return;
        QString mode = "prepare";
        bool protectedDraft = false;
        const auto profile = home() + "/device";
        // A PC that has ChubbyLight, or had it, keeps its Hive and settings.
        if (!checkOnly && (isInstalled() || known())) mode = "change";
        else if (!checkOnly && QFileInfo::exists(profile + "/profile.bin")) {
            QByteArray result;
            if (!execute(chubby::runtime() + "/PrepareHive.exe", {"draft",profile}, &result)) {
                mode = "recover";
                protectedDraft = QJsonDocument::fromJson(result).object()["password"].toBool();
            }
        }
        if (!load("Prepare", {{"mode",mode}, {"protectedDraft",protectedDraft}})) return;
        connect(rootObject(), SIGNAL(prepare()), this, SLOT(prepare()), Qt::QueuedConnection);
        connect(rootObject(), SIGNAL(install()), this, SLOT(openFile()));
        connect(rootObject(), SIGNAL(closeRequested()), this, SLOT(finish()));
    }

private slots:
    void prepare();
    void openFile()
    {
        if (rootObject()->property("busy").toBool()) return;
        if (rootObject()->property("mode").toString() == "change") return change();
        if (!output.isEmpty()) hand(output);
    }

private:
    static int everything()
    {
        int all = 0;
        for (const auto &feature : catalog()) all |= feature.toMap()["bit"].toInt();
        return all;
    }
    // The other file goes on from here. This one has every feature, so nothing has to be downloaded.
    void hand(const QString &file)
    {
        releaseSetup();  // It needs the same lock.
        qputenv("CHUBBYLIGHT_FEATURES", QDir::toNativeSeparators(source).toUtf8());
        if (QProcess::startDetached(file, {}, QFileInfo(file).absolutePath())) close();
        else rootObject()->setProperty("errorText",tr("Open the private file from the folder where you saved it."));
    }
    void change();
    QString source, output;
    void closeEvent(QCloseEvent *event) override
    {
        if (rootObject()->property("busy").toBool()) event->ignore();
        else QQuickView::closeEvent(event);
    }
};

// The version of this file without an invitation. Setup shows what is on this PC and what can change.
void Prepare::change()
{
    const auto file = handover() + "/ChubbyLight.exe";
    run([file,runner=source]() -> QString {
        const auto mask = QString::number(everything());
        QDir(handover()).removeRecursively();
        if (!QDir().mkpath(handover()) || execute(runner, {"--prepare",mask,file})) return tr("Can’t prepare ChubbyLight. Check the available space and try again.");
        return {};
    }, [this,file] { hand(file); });
}

void Prepare::prepare()
{
    if (rootObject()->property("busy").toBool()) return;
    const bool recover = rootObject()->property("mode").toString() == "recover";
    auto options = rootObject()->property("accessOptions");
    if (recover) options = QVariantMap{{"password",rootObject()->property("recoveryPassword")}};
    else if (options.metaType() == QMetaType::fromType<QJSValue>()) options = options.value<QJSValue>().toVariant();
    const auto data = QJsonDocument::fromVariant(options);
    if (!data.isObject() || data.object().size() != (recover ? 1 : 4)) {
        rootObject()->setProperty("errorText",tr("Couldn’t read your access settings. Close setup and open it again."));
        return;
    }
    const auto policy = data.toJson(QJsonDocument::Compact) + '\n';
    output = chooseOutput(this);
    if (output.isEmpty()) return;
    const auto service = chubby::runtime() + "/PrepareHive.exe";
    run([file=output,runner=source,policy,recover,service]() -> QString {
        // The private file proves the membership and nothing else. Each PC chooses its features when it is opened there.
        const QString mask = "0";
        if (QFileInfo::exists(file)) return tr("Choose a new file name. Your existing file hasn’t changed.");
        const auto profile = home() + "/device";
        if (!recover && QFileInfo::exists(profile)) return tr("A Hive already exists. Use your private file or make a copy in ChubbyLight.");
        if (!QDir().mkpath(home())) return tr("Can’t create the ChubbyLight folder.");
        QTemporaryDir temp(home() + "/prepare-XXXXXX");
        const auto invitation = temp.filePath("household.bin");
        const auto draft = temp.filePath("device");
        if (!temp.isValid()) return tr("Can’t create a temporary folder. %1").arg(temp.errorString());
        QString failure;
        const int code = execute(service, {recover ? "recover" : "prepare-configured", recover ? profile : draft, invitation},
                                 nullptr, policy, &failure);
        if (code) {
            if (!failure.isEmpty()) return failure;
            switch (code) {
            case 1: break;
            case 2: return tr("Couldn’t read the settings sent to the setup service.");
            case 3: return tr("Couldn’t apply your access settings. Check your choices and try again.");
            case 4: return tr("Couldn’t save the invitation. Check your free space and folder permissions.");
            default: return tr("The setup service stopped with code %1.").arg(code);
            }
            return recover ? tr("Check your Hive password and try again.") : tr("Can’t create a device profile on this PC.");
        }
        QTemporaryDir outputDir(QFileInfo(file).absolutePath() + "/.chubby-XXXXXX");
        const auto candidate = outputDir.filePath("ChubbyLight.exe");
        if (!outputDir.isValid() || execute(runner, {"--prepare",mask,candidate,invitation}) ||
            execute(runner, {"--verify",mask,candidate}) || (!recover && !QDir().rename(draft, profile)))
            return tr("Couldn’t create the private file. Choose a writable folder with enough free space.");
        if (!MoveFileW(qUtf16Printable(candidate), qUtf16Printable(file))) {
            if (!recover && !QDir().rename(profile, draft)) return tr("Couldn’t save the file or undo setup. Check the ChubbyLight folder.");
            return tr("Couldn’t save the private file. Choose a new file name and try again.");
        }
        return {};
    }, [this] { rootObject()->setProperty("prepared",true); });
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    SetErrorMode(SEM_FAILCRITICALERRORS);  // See Start.cpp.
    app.setWindowIcon(QIcon(":/ui/art/ChubbyLight.svg"));
    const auto args = app.arguments();
    if (args.size() == 2 && args[1] == "--check-setup") {
        Prepare check({}, true);
        return check.rootObject() && check.rootObject()->property("step") == "welcome" ? 0 : 1;
    }
    if (args.size() != 2) return 2;
    Prepare window(args[1]);
    if (!window.rootObject()) return window.status() == QQuickView::Error ? 1 : 0;
    window.show();
    return app.exec();
}

#include "Prepare.moc"
