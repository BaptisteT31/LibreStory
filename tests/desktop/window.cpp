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
#include <algorithm>
#include <cstdio>
#include <vector>

#include "apps/desktop/curve.hpp"
#include "apps/desktop/exporter.hpp"
#include "apps/desktop/histogram.hpp"
#include "apps/desktop/languages.hpp"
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

// Every language is shown at once, without losing a choice or the edit.
void languages(const QDir& place) {
    QSettings().setValue(QStringLiteral("window/language"), QStringLiteral("en"));
    Languages::start();
    Start start;
    CHECK(start.editor.openProject(QUrl::fromLocalFile(place.filePath(QStringLiteral("trip")))));
    start.timeline->pick(20, 10);
    QTest::qWait(100);
    start.timeline->setProperty("blend", 2);
    auto* format = start.window->findChild<QObject*>(QStringLiteral("format"));
    auto* blend = start.window->findChild<QObject*>(QStringLiteral("blend"));
    auto* menu = start.window->findChild<QObject*>(QStringLiteral("languageMenu"));
    CHECK(format && blend && menu && blend->property("currentIndex") == 2);
    CHECK(format->setProperty("currentIndex", 3));
    const auto length = start.item("whole")->property("text");
    std::vector<QString> codes;
    for (const auto& one : Languages::list()) {
        const auto language = one.toMap();
        codes.push_back(language[QStringLiteral("code")].toString());
        start.click("language");
        CHECK(QTest::qWaitFor([&] { return menu->property("opened").toBool(); }, 5000));
        auto* entry = start.window->findChild<QQuickItem*>(QStringLiteral("language_") + codes.back());
        CHECK(entry && entry->property("text") == language[QStringLiteral("name")]);
        QTest::mouseClick(start.window, Qt::LeftButton, {}, entry->mapToScene({entry->width() / 2, entry->height() / 2}).toPoint());
        CHECK(QTest::qWaitFor([&] { return Languages::chosen() == codes.back() && !menu->property("visible").toBool(); }, 5000));
        QTest::qWait(50);
        CHECK(start.item("language")->property("text") == language[QStringLiteral("name")]);
        CHECK(format->property("currentIndex") == 3 && blend->property("currentIndex") == 2 && start.item("whole")->property("text") == length);
        for (const int width : {780, 1100}) {
            start.window->resize(width, width == 780 ? 480 : 740);
            QTest::qWait(50);
            start.save(qPrintable(QStringLiteral("window-%1-%2.png").arg(codes.back()).arg(width)));
        }
        // The bar leaves room for everything in it, also in long words.
        const auto* last = start.item("export");
        const auto* before = start.item("addTrack");
        CHECK(before->mapToScene({before->width(), 0}).x() <= last->mapToScene({0, 0}).x() && last->mapToScene({last->width(), 0}).x() <= start.window->width());
    }
    for (const char* code : {"de", "en", "es", "fr", "it"}) CHECK(std::ranges::find(codes, QLatin1String(code)) != codes.end());
    const auto shows = [&](const char* code, const char* undo, const char* format0, const char* one, const char* two) {
        CHECK(QMetaObject::invokeMethod(start.window, "speak", Q_ARG(QVariant, QString::fromLatin1(code))));
        CHECK(start.item("undo")->property("text") == QString::fromUtf8(undo) && format->property("displayText") == QString::fromUtf8(format0));
        // Counts, of a class of the program.
        CHECK(Editor::tr("%n media file(s) found", nullptr, 1) == QString::fromUtf8(one) && Editor::tr("%n media file(s) found", nullptr, 2) == QString::fromUtf8(two));
    };
    shows("fr", "Annuler", "SRT, seulement les textes", "1 fichier retrouvé", "2 fichiers retrouvés");
    shows("de", "Rückgängig", "SRT, nur die Texte", "1 Datei gefunden", "2 Dateien gefunden");
    shows("en", "Undo", "SRT, only the texts", "1 media file found", "2 media files found");
    // A language that is not there any more is as if none was chosen.
    QSettings().setValue(QStringLiteral("window/language"), QStringLiteral("xx"));
    CHECK(Languages::chosen().isEmpty() && std::ranges::find(codes, Languages::current()) != codes.end());
}

} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
    keepFullSpeed();
    mediaServices() = [] { return startService(MEDIA_PROGRAM); };
    qmlRegisterType<Timeline>("LibreStory", 1, 0, "Timeline");
    qmlRegisterType<Preview>("LibreStory", 1, 0, "Preview");
    qmlRegisterType<Player>("LibreStory", 1, 0, "Player");
    qmlRegisterType<Exporter>("LibreStory", 1, 0, "Exporter");
    qmlRegisterType<CurveEditor>("LibreStory", 1, 0, "CurveEditor");
    qmlRegisterType<Histogram>("LibreStory", 1, 0, "Histogram");
    qmlRegisterType<Languages>("LibreStory", 1, 0, "Languages");
    qmlRegisterType<Speech>("LibreStory", 1, 0, "Speech");
    qmlRegisterType<Thumbnail>("LibreStory", 1, 0, "Thumbnail");
    qmlRegisterUncreatableType<Editor>("LibreStory", 1, 0, "Editor", QString());
    const QTemporaryDir own, projects; // not the settings of the person who runs this
    QGuiApplication::setOrganizationName(QStringLiteral("LibreStory"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, own.path());
    barsAndPosters(QDir(projects.path()));
    languages(QDir(projects.path()));
    CHECK(warnings == 0);
}
