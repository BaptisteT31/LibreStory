// SPDX-License-Identifier: GPL-3.0-only
// Drives the real window with events sent to it. The user's cursor is not used.
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>
#include <source_location>

#include "apps/desktop/preview.hpp"
#include "apps/desktop/timeline.hpp"
#include "platform/windows/files.hpp"
#include "tests/check.hpp"
#include "tests/media/fixture.hpp"

using namespace librestory;

namespace {

class FullDisk : public WindowsFiles {
public:
    bool full = false;
    bool write(const std::filesystem::path& p, std::string_view d) override { return !full && WindowsFiles::write(p, d); }
    bool writeAt(const std::filesystem::path& p, std::uint64_t o, std::string_view d) override {
        return !full && WindowsFiles::writeAt(p, o, d);
    }
};

const std::vector<Clip>& clips(const Editor& editor, std::size_t track) {
    static std::shared_ptr<const Sequence> keep;
    keep = editor.sequence();
    return keep->tracks[track]->clips;
}

} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
    qmlRegisterType<Timeline>("LibreStory", 1, 0, "Timeline");
    qmlRegisterType<Preview>("LibreStory", 1, 0, "Preview");
    qmlRegisterUncreatableType<Editor>("LibreStory", 1, 0, "Editor", QString());
    QTemporaryDir first, second, fourth, fifth; // outlive the editor, which locks its project
    const auto files = std::make_shared<FullDisk>();
    Editor editor(files);
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("editor"), QVariant::fromValue(&editor)}});
    int warnings = 0;
    QObject::connect(&engine, &QQmlEngine::warnings, [&](const auto& list) { warnings += static_cast<int>(list.size()); });
    engine.load(QUrl::fromLocalFile(QString::fromUtf8(argc > 1 ? argv[1] : MAIN_QML)));
    CHECK(engine.rootObjects().size() == 1);
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().constFirst());
    CHECK(window && QTest::qWaitForWindowExposed(window));
    auto* timeline = window->findChild<Timeline*>();
    CHECK(timeline);
    const auto save = [&](const char* name) {
        QTest::qWait(50);
        const QImage image = window->grabWindow();
        CHECK(!image.isNull());
        CHECK(image.save(QCoreApplication::applicationDirPath() + QLatin1Char('/') + QLatin1String(name)));
        return image;
    };
    const auto at = [&](std::int64_t frame, std::size_t track) {
        return timeline->mapToScene(timeline->position(frame, track)).toPoint();
    };
    save("window-empty.png");

    const QUrl folder = QUrl::fromLocalFile(first.path());
    CHECK(!editor.openProject(folder) && !editor.isOpen());
    CHECK(editor.createSample(folder) && editor.saved() && !editor.canUndo());
    CHECK(!editor.createSample(folder)); // refused, and the open project survives
    CHECK(editor.isOpen() && clips(editor, 0).size() == 40);
    CHECK(timeline->trackNames() == QStringList({"V2", "V1", "A1"}));
    const auto start = digest(*editor.sequence());
    QTest::qWait(50);

    // Select by click, split by key. The linked sound is cut with the picture.
    QTest::mouseClick(window, Qt::LeftButton, {}, at(30, 0));
    CHECK(timeline->playhead() == 30 && timeline->selected() == clips(editor, 0)[0].id);
    QTest::keyClick(window, Qt::Key_S);
    CHECK(clips(editor, 0).size() == 41 && clips(editor, 0)[0].frames.end == 30);
    CHECK(clips(editor, 2).size() == 41 && clips(editor, 2)[0].frames.end == 30);
    CHECK(editor.saved() && editor.canUndo());
    // The clips are really on screen, and the cut shows between the halves.
    const QImage image = save("window-split.png");
    const auto color = [&](std::int64_t frame, std::size_t track) {
        return image.pixelColor(at(frame, track) * image.devicePixelRatio());
    };
    CHECK(color(10, 0) == QColor(0x30, 0x59, 0x81) && color(10, 2) == QColor(0x19, 0x66, 0x5f));
    CHECK(color(10, 1) == QColor(0x20, 0x26, 0x2e)); // empty overlay track
    QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
    CHECK(digest(*editor.sequence()) == start && editor.canRedo());

    // Drag the last clip of a run into the gap after it. One drag is one undo.
    const Clip dragged = clips(editor, 0)[4];
    const QPoint from = at(dragged.frames.start + 20, 0);
    QTest::mousePress(window, Qt::LeftButton, {}, from);
    for (int i = 1; i <= 20; ++i) QTest::mouseMove(window, from + QPoint(i, 0));
    CHECK(digest(*editor.sequence()) == start); // nothing changes before the release
    QTest::mouseRelease(window, Qt::LeftButton, {}, from + QPoint(20, 0));
    CHECK(clips(editor, 0)[4].frames.start == dragged.frames.start + 20);
    CHECK(clips(editor, 2)[4].frames.start == dragged.frames.start + 20);
    CHECK(editor.undo() && digest(*editor.sequence()) == start && !editor.canUndo());

    // A drag onto a neighbor is refused and explained.
    QTest::mousePress(window, Qt::LeftButton, {}, at(70, 0));
    QTest::mouseMove(window, at(100, 0));
    QTest::mouseRelease(window, Qt::LeftButton, {}, at(100, 0));
    CHECK(digest(*editor.sequence()) == start && !editor.message().isEmpty());

    // Zoom keeps the frame under the pointer in place.
    const QPointF pointer = at(200, 0);
    QWheelEvent wheel(pointer, window->mapToGlobal(pointer), {}, {0, 120}, Qt::NoButton, Qt::ControlModifier,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(window, &wheel);
    CHECK(timeline->zoom() > 1.1 && std::abs(at(200, 0).x() - pointer.x()) <= 1);

    // A full disk keeps the edit and says so. The next save catches up.
    files->full = true;
    QTest::mouseClick(window, Qt::LeftButton, {}, at(30, 0));
    QTest::keyClick(window, Qt::Key_Delete);
    CHECK(clips(editor, 0).size() == 39 && !editor.saved() && !editor.message().isEmpty());
    files->full = false;
    QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
    CHECK(editor.saved());
    const auto last = digest(*editor.sequence());

    CHECK(editor.createSample(QUrl::fromLocalFile(second.path()))); // releases the first project
    CHECK(editor.openProject(folder) && digest(*editor.sequence()) == last && !editor.canUndo());
    CHECK(window->minimumWidth() == 780);
    window->resize(780, 420);
    save("window-small.png");

    // Import. The numbers drawn in the pictures show which one is on screen.
    auto* preview = window->findChild<Preview*>();
    CHECK(preview && preview->message().isEmpty()); // the clip here was removed
    timeline->goTo(200);
    CHECK(preview->message().contains(QStringLiteral("no media")));
    const auto wait = [&](auto&& done, std::source_location where = std::source_location::current()) {
        QElapsedTimer timer;
        for (timer.start(); !done(); QTest::qWait(5))
            if (timer.elapsed() > 20000) {
                std::fprintf(stderr, "Line %u waited too long\n", static_cast<unsigned>(where.line()));
                std::exit(1);
            }
    };
    const auto onScreen = [&] {
        wait([&] { return preview->settled(); });
        QTest::qWait(30);
        const QImage grabbed = window->grabWindow();
        const qreal ratio = grabbed.devicePixelRatio();
        const QSizeF size = QSizeF(fixtureWidth, fixtureHeight).scaled(preview->size(), Qt::KeepAspectRatio);
        const QPointF corner = preview->mapToScene({(preview->width() - size.width()) / 2, (preview->height() - size.height()) / 2});
        int value = 0;
        for (int bit = 0; bit < 16; ++bit) {
            const QPointF block(48 + bit % 8 * 32, 48 + bit / 8 * 64);
            const int level = grabbed.pixelColor(((corner + block * size.width() / fixtureWidth) * ratio).toPoint()).lightness();
            if (level > 190) value |= 1 << bit;
            else if (level > 60) return -1;
        }
        return value;
    };
    const auto goTo = [&](std::int64_t frame) {
        timeline->goTo(frame);
        return onScreen();
    };
    const QDir place(fifth.path());
    CHECK(place.mkdir(QStringLiteral("project")) && place.mkdir(QStringLiteral("project/media")));
    const auto file = [&](const char* name) { return std::filesystem::path(place.filePath(QLatin1String(name)).toStdWString()); };
    const auto url = [&](const char* name) { return QUrl::fromLocalFile(place.filePath(QLatin1String(name))); };
    Fixture picture;
    AudioFixture sound;
    for (int i = 0; i < 90; ++i) picture.times.push_back(i * 1001);
    sound.samples.resize(2 * 48048); // one second of silence, shorter than the picture
    write(file("picture.mkv"), picture);
    write(file("sound.wav"), sound);
    mux(file("project/media/both.mkv"), file("picture.mkv"), file("sound.wav"));
    const QUrl both = QUrl::fromLocalFile(place.filePath(QStringLiteral("project/media/été 1.mkv")));
    CHECK(QFile::rename(place.filePath(QStringLiteral("project/media/both.mkv")), both.toLocalFile()));

    CHECK(editor.createProject(url("project")) && editor.sequence()->rate == Rational{30});
    CHECK(editor.importMedia({both}) && editor.importing() && !editor.importMedia({both}));
    wait([&] { return !editor.importing(); });
    CHECK(editor.saved() && editor.canUndo() && editor.sequence()->rate == Rational(30000, 1001));
    CHECK(timeline->trackNames() == QStringList({"V1", "A1"}));
    CHECK(clips(editor, 0).size() == 1 && clips(editor, 0)[0].frames == (Range{0, 90}));
    CHECK(clips(editor, 1).size() == 1 && clips(editor, 1)[0].frames == (Range{0, 30}));
    CHECK(clips(editor, 0)[0].link && clips(editor, 0)[0].link == clips(editor, 1)[0].link);
    CHECK(editor.sequence()->assets.begin()->second.file == "media/\xc3\xa9t\xc3\xa9 1.mkv"); // moves with the project
    CHECK(onScreen() == 0);
    for (int frame = 0; frame < 90; ++frame) CHECK(goTo(frame) == frame);
    for (const int frame : {89, 3, 47, 48, 49, 12}) CHECK(goTo(frame) == frame);
    save("window-import.png");
    CHECK(goTo(90) == 0 && preview->message().isEmpty()); // black after the end

    for (int frame = 89; frame >= 0; --frame) CHECK(goTo(frame) == frame); // prepared in groups

    // Fast scrubbing ends on the right picture.
    for (int i = 0; i < 300; ++i) {
        timeline->goTo(i * 37 % 90);
        QCoreApplication::processEvents();
    }
    CHECK(goTo(71) == 71 && preview->shownFrame() == 71);

    // A late result never replaces a newer answer that needed no decoding.
    timeline->goTo(60);
    timeline->goTo(90);
    QTest::qWait(500);
    CHECK(preview->shownFrame() == 90 && onScreen() == 0);

    // An edit changes the picture under a playhead that does not move.
    CHECK(goTo(20) == 20);
    CHECK(editor.apply(SlipClip{clips(editor, 0)[0].id, Rational{0}}));
    CHECK(editor.apply(TrimHead{clips(editor, 0)[0].id, 10}) && editor.apply(MoveClip{clips(editor, 0)[0].id, -10}));
    CHECK(onScreen() == 30);
    CHECK(editor.undo() && editor.undo() && onScreen() == 20);

    // The second import goes after the first, with an absolute path.
    CHECK(editor.importMedia({url("picture.mkv"), url("sound.wav")}));
    wait([&] { return !editor.importing(); });
    CHECK(clips(editor, 0).size() == 2 && clips(editor, 0)[1].frames == (Range{90, 180}) && !clips(editor, 0)[1].link);
    CHECK(clips(editor, 1).size() == 2 && clips(editor, 1)[1].frames == (Range{180, 210}));
    CHECK(goTo(93) == 3);

    // Refusals change nothing.
    const auto kept = digest(*editor.sequence());
    QFile text(place.filePath(QStringLiteral("text.mp4")));
    CHECK(text.open(QIODevice::WriteOnly) && text.write("not a video") > 0);
    text.close();
    CHECK(editor.importMedia({url("text.mp4")}));
    wait([&] { return !editor.importing(); });
    CHECK(editor.message().contains(QStringLiteral("text.mp4")));
    CHECK(!editor.importMedia({QUrl(QStringLiteral("file://server/share/a.mp4"))}));
    CHECK(!editor.importMedia({QUrl(QStringLiteral("https://example.com/a.mp4"))}));
    CHECK(digest(*editor.sequence()) == kept);
    CHECK(editor.mediaPath({Rational{0}, Rational{1}, "//server/share/a.mp4"}).empty());
    CHECK(editor.mediaPath({Rational{0}, Rational{1}, "\\\\server\\share\\a.mp4"}).empty());

    for (const char* mixed : {"/\\server/a.mp4", "\\/server/a.mp4", "\\\\?\\UNC\\server\\a.mp4", ""})
        CHECK(editor.mediaPath({Rational{0}, Rational{1}, mixed}).empty());

    // A stopped import, or one for a project that was closed, adds nothing.
    CHECK(editor.importMedia({both}));
    editor.cancelImport();
    CHECK(!editor.importing());
    QTest::qWait(300);
    CHECK(digest(*editor.sequence()) == kept);
    CHECK(editor.importMedia({both}) && editor.openProject(folder) && !editor.importing());
    QTest::qWait(300);
    CHECK(digest(*editor.sequence()) == last);

    // After reopening, the picture comes back. A missing file is explained.
    CHECK(editor.openProject(url("project")) && digest(*editor.sequence()) == kept && goTo(7) == 7);
    CHECK(editor.openProject(folder));
    // Files of a closed project are released, so its folder can move.
    wait([&] { return QFile::rename(place.filePath(QStringLiteral("project")), place.filePath(QStringLiteral("moved"))); });
    CHECK(editor.openProject(url("moved")) && goTo(8) == 8);
    CHECK(editor.openProject(folder));
    wait([&] { return QFile::remove(place.filePath(QStringLiteral("moved/media/été 1.mkv"))); });
    CHECK(editor.openProject(url("moved")));
    timeline->goTo(9);
    wait([&] { return preview->settled(); });
    CHECK(preview->message().contains(QStringLiteral("missing")) && goTo(95) == 5);
    save("window-missing.png");

    // 10,000 clips: the whole edit in view, then one screen of it.
    Session large = *Session::create({25}, 48000);
    const AssetId asset = *large.addAsset({Rational{0}, Rational{10}});
    std::vector<InsertClip> inserts;
    for (int t = 0; t < 12; ++t) {
        const TrackId track = large.addTrack(t < 6 ? TrackKind::Video : TrackKind::Audio);
        for (std::int64_t i = 0; i < 834; ++i)
            inserts.push_back({track, {{}, {}, asset, {i * 50, i * 50 + 45}, Rational{0}, Rational{1}, false}});
    }
    CHECK(large.apply(large.revision(), inserts));
    QTemporaryDir third;
    CHECK(ProjectStore::create(files, third.path().toStdWString(), large));
    CHECK(editor.openProject(QUrl::fromLocalFile(third.path())));
    window->resize(1100, 640);
    for (const int notches : {-40, 24}) {
        const QPointF corner = timeline->mapToScene({0, 10});
        QWheelEvent turn(corner, window->mapToGlobal(corner), {}, {0, notches * 120}, Qt::NoButton,
                         Qt::ControlModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(window, &turn);
        QElapsedTimer timer;
        timer.start();
        CHECK(!window->grabWindow().isNull());
        std::printf("10,008 clips at %.2f px per frame: %lld ms\n", timeline->zoom(), timer.elapsed());
        save(notches < 0 ? "window-overview.png" : "window-detail.png");
    }
    CHECK(editor.createSample(QUrl::fromLocalFile(fourth.path())));
    CHECK(warnings == 0);
}
