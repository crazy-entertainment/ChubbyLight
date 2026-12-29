#pragma once

#include "Components.h"
#include "SetupWindow.h"
#include <QJsonObject>
#include <QProcess>
#include <QTimer>

// The private ChubbyLight.exe on a PC: it sets the PC up and lets it join, brings another version, or changes the features. Settings opens it for the last
// one, see Home::changeFeatures().
class Setup final : public SetupWindow {
    Q_OBJECT
public:
    Setup(const QString &source, const QString &selection);

private slots:
    void install();
    void submitCredential(QString value);
    void cancelEnrollment();
    void joinLater();
    void chooseFile();
    void finish();
    void showFolder();

private:
    // The page that fits this file on this PC. Empty after a message if there is none.
    QVariantMap look();
    static QByteArray ask();
    static bool tell(const QList<QJsonObject> &commands);
    static QString installHere(const QString &file, const QString &mask, bool activate);
    static QString version(const QString &program, const QStringList &question);
    QString recognize();
    QString mode() const;
    // The private file or whatever else was opened, and what gets installed in the end.
    QString source, selection, assembled, attempt, challenge, joinError, joinDirectory;
    QJsonObject change;  // What someone chose in Settings.
    Components components;
    bool rejoining = false, updating = false;
    QProcess enrollment;
    QProcess asking;
    QTimer poll;
    bool approved = false, later = false;
    void useSources();
    void knock();
    void proceed();
    void applyChange();
    // The ID of this PC, or nothing if it couldn't be saved.
    QByteArray chooseRule(const QString &directory);
    QList<QJsonObject> accessOrders() const;
    void startEnrollment();
    void readEnrollment();
    void finishInstall();
    void closeEvent(QCloseEvent *event) override;
};
