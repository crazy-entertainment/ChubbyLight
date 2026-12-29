// components-test.exe <Runner.exe or a file of ours> <features> <list or "any"> <output> <sources...>: gets features as setup does and says what came of it.
#include "Components.h"
#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <cstdio>

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const auto given = app.arguments();
    if (given.size() < 5) return 2;
    Components components(given[1]);
    for (const auto &source : given.mid(5)) components.add(source);
    qint64 loaded = 0;
    QObject::connect(&components, &Components::progress, &app, [&](qint64 done, qint64) { loaded = done; });
    QObject::connect(&components, &Components::finished, &app, [&](QVariantMap answer) {
        answer["complete"] = answer.isEmpty() && QFile::copy(components.result(), given[4]);
        answer["loaded"] = loaded;
        std::puts(QJsonDocument(QJsonObject::fromVariantMap(answer)).toJson(QJsonDocument::Compact).constData());
        app.quit();
    });
    components.collect(given[2].toInt(), given[3]);
    return app.exec();
}
