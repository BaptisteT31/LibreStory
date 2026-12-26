// SPDX-License-Identifier: GPL-3.0-only
#include <QCommandLineParser>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QSettings>
#include <QStandardPaths>

#include "apps/desktop/curve.hpp"
#include "apps/desktop/exporter.hpp"
#include "apps/desktop/histogram.hpp"
#include "apps/desktop/languages.hpp"
#include "apps/desktop/player.hpp"
#include "apps/desktop/preview.hpp"
#include "apps/desktop/speech.hpp"
#include "platform/windows/sound_output.hpp"
#include "platform/windows/files.hpp"

int main(int argc, char** argv) {
    using namespace librestory;
    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("LibreStory"));
    QGuiApplication::setOrganizationName(QStringLiteral("LibreStory"));
    QSettings::setDefaultFormat(QSettings::IniFormat); // a file in the roaming folder of the user
    QCommandLineParser options;
    const QCommandLineOption own(QStringLiteral("settings"), QStringLiteral("Keep the settings and the cache in this folder."), QStringLiteral("folder"));
    options.addOption(own);
    options.addPositionalArgument(QStringLiteral("project"), QStringLiteral("The folder of a project to open."));
    options.process(app);
    const QString apart = options.value(own);
    if (!apart.isEmpty()) QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, apart);
    const std::filesystem::path cache = (apart.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::CacheLocation) : apart + QStringLiteral("/cache")).toStdWString();
    Waveforms::store() = cache / "sounds";
    Editor::posters() = cache / "projects";
    qmlRegisterType<Timeline>("LibreStory", 1, 0, "Timeline");
    qmlRegisterType<Preview>("LibreStory", 1, 0, "Preview");
    qmlRegisterType<Player>("LibreStory", 1, 0, "Player");
    qmlRegisterType<Exporter>("LibreStory", 1, 0, "Exporter");
    qmlRegisterType<CurveEditor>("LibreStory", 1, 0, "CurveEditor");
    qmlRegisterType<Histogram>("LibreStory", 1, 0, "Histogram");
    qmlRegisterType<Languages>("LibreStory", 1, 0, "Languages");
    qmlRegisterType<Thumbnail>("LibreStory", 1, 0, "Thumbnail");
    qmlRegisterType<Speech>("LibreStory", 1, 0, "Speech");
    qmlRegisterUncreatableType<Editor>("LibreStory", 1, 0, "Editor", QStringLiteral("Created by the application"));

    Languages::start();
    const PlaybackPriority priority; // this thread moves the picture
    Editor editor(std::make_shared<WindowsFiles>());
    if (const QStringList projects = options.positionalArguments(); !projects.isEmpty()) editor.openProject(QUrl::fromLocalFile(projects.front()));
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("editor"), QVariant::fromValue(&editor)}});
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.load(QUrl(QStringLiteral("qrc:/Main.qml")));
    return app.exec();
}
