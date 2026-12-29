#pragma once

#include <QProcess>
#include <QQuickView>
#include <QTimer>
#include <QVariantMap>
#include "Components.h"
#include "Welcome.h"
#include <functional>
#include <windows.h>
#include <shellapi.h>

class Pictures;
class QLocalServer;

class Home final : public QQuickView {
    Q_OBJECT
public:
    static constexpr int RestartRequested = 42;
    explicit Home(bool trayOnly);
    static bool installed();
    ~Home() override;

private slots:
    void connectRequested(QVariant request);
    void previewRequested(QString id, bool all, QString screen);
    void wakeRequested(QString id);
    void networkRequested();
    void startupRequested(bool enabled);
    void pauseRequested(bool enabled);
    void pauseHosting(int hours);
    void previewModeRequested(QString mode);
    void ruleRequested(QString id, QString rule, QString password);
    void answerRequested(QString id, QString certificate, bool allow, bool joining, QString password);
    void credentialSubmitted(QString value);
    void joinRequested(bool retry);
    void hiveRequested(QVariant command);
    void welcomeRequested(QVariant request);
    void answerGuest(QString id, bool yes);
    void changeFeatures(QVariant change);
    void exportFeatures();
    void fetchComponents(QString list, int features, bool choose);
    void disconnectRequested();
    void runFeature(QString name, QString argument);
    void listSpeakers();
    void chooseSpeaker(QString name);
    void featureSession(QString name, QString start, bool sendResult);
    void updateFileMenu();
    void saveSettings();
    void allowFeature(QString id, QString name, bool enabled);
    void stopFeature(QString name, bool stopped);
    void receiveFeature(QString id, QString name, int mask);
    void lookAround();
    void reveal();
    void showViewer(QString session);
    void disconnectViewer(QString session);
    void stopAllRequested();
    void stopSharingRequested();
    void hideWindow();
    void finishExit();
    void hostOptionsRequested(QVariant options);
    void orderDimmer();
    void warmUp();
    void dropPictures();
    void ownPictureRequested();
    void orderRibbon();

private:
    QProcess service;
    QMap<QString, QProcess *> sessions;
    QTimer poll;
    QTimer saveChoices;
    NOTIFYICONDATAW tray{};
    bool trayReady = false;
    bool shortcutRegistered = false;
    bool shortcutUnavailable = false;
    void updateShortcut(bool needed);
    bool playing = false;
    bool keepStreaming = false;
    bool cancelledToTray = false;
    bool requested = false;
    bool stopped = false;
    HANDLE reopen = nullptr;
    QString commandError, attempt, output, sessionId, lastPeer;
    QString arriving;  // A picture on its way to the page, which nothing there refers to yet.
    bool exporting = false;
    Welcome welcome;
    std::unique_ptr<Components> components;  // What an update needs and no other PC has.
    QString guest;  // What someone is adding: "pc", "phone" or nothing.
    void exportFile(const QJsonObject &response);
    void pack(const QString &file, const QString &mask, const QByteArray &invitation, std::function<void(bool)> done);
    void send(const QJsonObject &command);
    void sendAndRefresh(const QJsonObject &command);
    void closeSessions();
    void updateScreens();
    void showFeatures(const QVariantMap &files);
    QStringList speakerNames;
    QVariantMap features;  // Their files, by name.
    bool featuresLoaded = false;
    QLocalServer *fileServer = nullptr;
    QMap<QString, QString> audience;  // Device ID to name, for tray notifications.
    QVariantList working;  // Which PCs work here through which feature.
    void restore();
    void readStatus();
    void notifyTray(const QString &text);
    static QList<HWND> viewerWindows(const QVariantMap &stream);
    static void activateViewer(const QList<HWND> &windows);
    static void letClose(const QList<HWND> &windows);
    QString returnFrom(const QString &session);
    void quitService();
    void beginReturn(const QVariantMap &stream, const QList<HWND> &windows);
    void handOver();
    void finishReturn();
    QWindow *layer(const char *name) const;
    void showPreview(QVariantMap preview, const char *receiver);
    QString keep(const QImage &image);
    static QImage lastPicture(HWND window);
    void shapeWindow();
    Pictures *pictures = nullptr;
    quint64 pictureCount = 0;
    QList<HWND> leaving;
    QString returned;
    bool handedOver = false;
    QTimer departure;
    ULONGLONG departureEnd = 0;
    void menu();
    int exitCode = -1;
    void exitFromTray(bool restart);
    void showEvent(QShowEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;
};
