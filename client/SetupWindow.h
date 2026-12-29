#pragma once

#include <QLockFile>
#include <QQuickView>
#include <functional>

class SetupWindow : public QQuickView {
public:
    static QString chooseOutput(QWindow *owner, const QString &name = "ChubbyLight.exe");
    static QString chooseInput(QWindow *owner);
    // Where a program of ours prepares a file for another one. The launcher empties it.
    static QString handover();
    // What features.json says about the features of this version.
    static QVariantList catalog();

protected:
    SetupWindow();
    // The user's identity and settings.
    static QString home();
    // The installed program, for everyone on this PC.
    static QString program();
    static bool isInstalled();
    // Whether this PC was part of a Hive before, with the program now removed.
    static bool known();
    // Which features the installed version has, as far as anything still says so.
    static int installedFeatures(const QByteArray &answer);
    // Installs this file here. The Hive and the settings of this PC stay as they are. Windows asks the user first.
    static QString update(const QString &file, const QString &mask);
    static int installSystem(const QString &file, const QString &mask);
    static bool createShortcut();
    static int execute(const QString &program, const QStringList &args, QByteArray *result = nullptr,
                       const QByteArray &input = {}, QString *failure = nullptr, int timeout = 120000);
    // When a version was built, as Runner.exe says it: "=", the hash of its list, the features and that. 0 if it is too old or damaged to say.
    static qint64 built(const QByteArray &answer);
    bool begin();
    bool load(const QString &page, QVariantMap initial);
    void run(std::function<QString()> task, std::function<void()> complete);

    void releaseSetup() { setupLock.unlock(); }

private:
    QLockFile setupLock;
};
