// SPDX-License-Identifier: GPL-3.0-only
// The parts of the window around the timeline: the bars, the welcome page and the list of projects.
#include <QGuiApplication>
#include <QImage>
#include <QQmlApplicationEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>
#include <cstdio>
#include <functional>

#include "apps/desktop/exporter.hpp"
#include "apps/desktop/histogram.hpp"
#include "apps/desktop/media_service.hpp"
#include "apps/desktop/player.hpp"
#include "apps/desktop/preview.hpp"
#include "apps/desktop/speech.hpp"
#include "platform/windows/files.hpp"
#include "tests/check.hpp"
#include "tests/media/fixture.hpp"

using namespace librestory;

namespace {

QQuickItem* named(QQuickItem* root, const QString& name) {
    if (root->objectName() == name) return root;
    for (auto* child : root->childItems())
        if (auto* found = named(child, name)) return found;
    return nullptr;
}

int warnings = 0;

// One start of the program.
struct Start {
    Editor editor{std::make_shared<WindowsFiles>()};
    QQmlApplicationEngine engine;
    QQuickWindow* window = nullptr;
    Timeline* timeline = nullptr;

    Start() {
        engine.setInitialProperties({{QStringLiteral("editor"), QVariant::fromValue(&editor)}});
        QObject::connect(&engine, &QQmlEngine::warnings, &engine, [](const auto& list) {
            for (const auto& warning : list) std::fprintf(stderr, "%s\n", qPrintable(warning.toString()));
            warnings += static_cast<int>(list.size());
        });
        engine.load(QUrl::fromLocalFile(QStringLiteral(MAIN_QML)));
        window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
        CHECK(window && QTest::qWaitForWindowExposed(window));
        timeline = window->findChild<Timeline*>();
        CHECK(timeline);
        QTest::qWait(50);
    }
    QQuickItem* item(const char* name) {
        auto* found = named(window->contentItem(), QString::fromUtf8(name));
        if (!found) std::fprintf(stderr, "no %s\n", name);
        CHECK(found);
        return found;
    }
    void click(const char* name) {
        auto* found = item(name);
        CHECK(found->isVisible() && found->isEnabled());
        QTest::mouseClick(window, Qt::LeftButton, {}, found->mapToScene({found->width() / 2, found->height() / 2}).toPoint());
        QTest::qWait(30);
    }
    void save(const char* name) { CHECK(window->grabWindow().save(QCoreApplication::applicationDirPath() + QLatin1Char('/') + QLatin1String(name))); }
};

void barsAndPosters(const QDir& place) {
    Editor::posters() = place.filePath(QStringLiteral("posters")).toStdWString();
    Fixture film;
    for (int i = 0; i < 90; ++i) film.times.push_back(i * 1001);
    write(place.filePath(QStringLiteral("film.mkv")).toStdWString(), film);
    const auto url = [&](const char* name) { return QUrl::fromLocalFile(place.filePath(QLatin1String(name))); };
    CHECK(place.mkdir(QStringLiteral("trip")) && place.mkdir(QStringLiteral("empty")));
    {
        Start start;
        // Without a project there is nothing to edit.
        for (const char* name : {"undo", "redo", "addText", "addCover", "export"}) CHECK(!start.item(name)->isEnabled());
        CHECK(start.item("welcomeNew")->isVisible() && start.item("welcomeOpen")->isVisible());
        CHECK(start.editor.createProject(url("trip")) && start.editor.importMedia({url("film.mkv")}));
        CHECK(QTest::qWaitFor([&] { return !start.editor.importing(); }, 20000));
        CHECK(!start.item("welcomeNew")->isVisible() && start.item("undo")->isEnabled() && !start.item("redo")->isEnabled() && start.item("export")->isEnabled());
        // The time and the length, below the picture.
        start.timeline->goTo(0);
        CHECK(std::abs(start.timeline->length() - 90 * 1.001 / 30) < 1e-9);
        CHECK(start.item("whole")->property("text") == QStringLiteral("/ 0:03.003"));
        start.click("oneForward");
        CHECK(start.timeline->playhead() == 1);
        start.click("toEnd");
        CHECK(start.timeline->playhead() == 90);
        start.click("oneBack");
        CHECK(start.timeline->playhead() == 89);
        start.click("toStart");
        CHECK(start.timeline->playhead() == 0);
        auto* player = start.window->findChild<Player*>();
        start.click("play");
        CHECK(player && player->playing());
        start.click("play");
        CHECK(!player->playing());
        // A drag over the times moves the playhead.
        start.timeline->zoomToFit();
        auto* scrub = start.item("scrub");
        const auto spot = [&](int frame) { return scrub->mapToScene({(frame + .5 - start.timeline->origin()) * start.timeline->zoom(), 8}).toPoint(); };
        const auto near = [&](std::int64_t frame) { return std::abs(start.timeline->playhead() - frame) <= 1; };
        QTest::mousePress(start.window, Qt::LeftButton, {}, spot(20));
        CHECK(near(20));
        QTest::mouseMove(start.window, spot(40));
        QTest::mouseMove(start.window, spot(60));
        QTest::mouseRelease(start.window, Qt::LeftButton, {}, spot(60));
        CHECK(near(60));
        start.save("window-transport.png");
        // The small pictures arrive a little later, and the first one is kept.
        CHECK(QTest::qWaitFor([&] { return !QDir(place.filePath(QStringLiteral("posters"))).entryList(QDir::Files).isEmpty(); }, 20000));
        CHECK(start.editor.createProject(url("empty")));
    }
    Start again;
    const auto recent = again.editor.recent();
    CHECK(recent.size() == 2 && recent[0].toMap()[QStringLiteral("name")] == QStringLiteral("empty") && recent[0].toMap()[QStringLiteral("poster")].toUrl().isEmpty());
    const QImage poster(recent[1].toMap()[QStringLiteral("poster")].toUrl().toLocalFile());
    CHECK(!poster.isNull() && std::abs(poster.width() * fixtureHeight - poster.height() * fixtureWidth) <= fixtureWidth);
    CHECK(QTest::qWaitFor([&] { return again.item("poster1")->property("status") == 1; }, 5000));
    CHECK(again.item("poster0")->property("status") == 0);
    again.save("window-welcome.png");
    again.click("forget1"); // the picture goes with the entry
    CHECK(again.editor.recent().size() == 1 && QDir(place.filePath(QStringLiteral("posters"))).entryList(QDir::Files).isEmpty());
}

} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
    mediaServices() = [] { return startService(MEDIA_PROGRAM); };
    qmlRegisterType<Timeline>("LibreStory", 1, 0, "Timeline");
    qmlRegisterType<Preview>("LibreStory", 1, 0, "Preview");
    qmlRegisterType<Player>("LibreStory", 1, 0, "Player");
    qmlRegisterType<Exporter>("LibreStory", 1, 0, "Exporter");
    qmlRegisterType<Histogram>("LibreStory", 1, 0, "Histogram");
    qmlRegisterType<Thumbnail>("LibreStory", 1, 0, "Thumbnail");
    qmlRegisterType<Speech>("LibreStory", 1, 0, "Speech");
    qmlRegisterUncreatableType<Editor>("LibreStory", 1, 0, "Editor", QString());
    const QTemporaryDir own, projects; // not the settings of the person who runs this
    QGuiApplication::setOrganizationName(QStringLiteral("LibreStory"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, own.path());
    barsAndPosters(QDir(projects.path()));
    CHECK(warnings == 0);
}
