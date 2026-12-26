// SPDX-License-Identifier: GPL-3.0-only
// Drives the real window with events sent to it. The user's cursor is not used.
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QSettings>
#include <QStyleHints>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>
#include <cmath>
#include <numbers>
#include <mutex>
#include <source_location>

#include "apps/desktop/curve.hpp"
#include "apps/desktop/exporter.hpp"
#include "apps/desktop/histogram.hpp"
#include "apps/desktop/languages.hpp"
#include "apps/desktop/player.hpp"
#include "apps/desktop/preview.hpp"
#include "apps/desktop/renderer.hpp"
#include "apps/desktop/speech.hpp"
#include "engine/video/grade.hpp"
#include "platform/windows/files.hpp"
#include "tests/check.hpp"
#include "tests/media/fixture.hpp"
#include "tests/workers/mark.hpp"
#include "tests/workers/speech_fake.hpp"

using namespace librestory;

namespace {

class FullDisk : public WindowsFiles {
public:
    bool full = false;
    std::wstring fullFor; // or only for files whose name begins like this
    bool write(const std::filesystem::path& p, std::string_view d) override { return !full && WindowsFiles::write(p, d); }
    bool writeAt(const std::filesystem::path& p, std::uint64_t o, std::string_view d) override {
        return !full && (fullFor.empty() || !p.filename().wstring().starts_with(fullFor)) && WindowsFiles::writeAt(p, o, d);
    }
};

// A sound device whose clock the test moves.
struct Speaker {
    std::mutex mutex;
    std::vector<std::int16_t> heard; // everything queued since the device was opened
    std::atomic<std::int64_t> played{0};
    std::atomic<int> opened{0};
    std::atomic<bool> running{false};
};

class FakeOutput : public SoundOutput {
public:
    explicit FakeOutput(Speaker& speaker) : speaker_(speaker) {
        const std::lock_guard lock(speaker_.mutex);
        speaker_.heard.clear();
        speaker_.played = 0;
        ++speaker_.opened;
    }
    ~FakeOutput() override { speaker_.running = false; }
    bool write(const std::int16_t* stereo, int count) override {
        const std::lock_guard lock(speaker_.mutex);
        if (static_cast<std::int64_t>(speaker_.heard.size() / 2) - speaker_.played > 8192) return false;
        speaker_.heard.insert(speaker_.heard.end(), stereo, stereo + count * 2);
        return true;
    }
    void start() override { speaker_.running = true; }
    std::int64_t played() override { return speaker_.played; }

private:
    Speaker& speaker_;
};

const std::vector<Clip>& clips(const Editor& editor, std::size_t track) {
    static std::shared_ptr<const Sequence> keep;
    keep = editor.sequence();
    return keep->tracks[track]->clips;
}

// Items made by a Repeater are not QObject children of the window.
QQuickItem* named(QQuickItem* root, const QString& name) {
    if (root->objectName() == name) return root;
    for (auto* child : root->childItems())
        if (auto* found = named(child, name)) return found;
    return nullptr;
}

// PNG and JPEG files, alone and in a project.
void stillPictures(const std::shared_ptr<FullDisk>& files) {
    const QTemporaryDir place;
    const auto path = [&](const char* name) { return std::filesystem::path(place.filePath(QString::fromUtf8(name)).toStdWString()); };
    // Red at the left. The right half is a hidden green.
    QImage logo(64, 32, QImage::Format_ARGB32);
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 64; ++x) logo.setPixel(x, y, x < 32 ? 0xffff0000 : 0x0000ff00);
    CHECK(logo.save(place.filePath(QStringLiteral("logo.png"))));
    const auto open = [&](const char* name) { return VideoReader::open(path(name), 0).value(); };
    {
        auto reader = open("logo.png");
        const auto shown = reader.show(0, 1000, 1000).value();
        CHECK(reader.still() && shown.width == 64 && shown.height == 32 && shown.transparent);
        CHECK(shown.pixels[31] == 0xffff0000 && shown.pixels[32] == 0x0000ff00);
        // Smaller, the hidden color does not appear at the edge. An odd width has a
        // column with both halves.
        const auto less = reader.show(0, 9, 1000).value();
        CHECK(less.width == 9 && less.height == 5 && less.pixels[4] >> 24 > 50 && less.pixels[4] >> 24 < 200 && less.transparent);
        for (int i = 0; i < 45; ++i) {
            const auto pixel = less.pixels[i];
            CHECK(pixel >> 24 == 0 || ((pixel >> 16 & 255) > 250 && (pixel >> 8 & 255) < 5));
        }
        CHECK(reader.indexAt(Rational{-86400}) == 0u && reader.indexAt(Rational{86399}) == 0u && !reader.indexAt(Rational{86400}));
        CHECK(reader.show(1, 10, 10).error() == Error::NoPicture && reader.read(0).error() == Error::UnsupportedMedia);
    }
    // A photo of every kind of turned camera. Red is at the top left once it is upright.
    QImage photo(96, 64, QImage::Format_RGB32);
    photo.fill(0xff0000ff);
    for (int y = 0; y < 24; ++y)
        for (int x = 0; x < 24; ++x) photo.setPixel(x, y, 0xffff0000);
    for (int turn = 1; turn <= 8; ++turn) {
        // What the camera stores is the upright picture turned back.
        QTransform back;
        if (turn == 2 || turn == 5 || turn == 7) back.scale(-1, 1);
        if (turn == 4) back.scale(1, -1);
        if (turn == 3) back.rotate(180);
        if (turn == 6 || turn == 7) back.rotate(-90);
        if (turn == 8 || turn == 5) back.rotate(90);
        QByteArray data;
        QBuffer buffer(&data);
        CHECK(buffer.open(QIODevice::WriteOnly) && photo.transformed(back).save(&buffer, "JPG", 95));
        QByteArray exif("\xff\xe1\x00\x22" "Exif\0\0" "MM\0\x2a\0\0\0\x08" "\0\x01" "\x01\x12\0\x03\0\0\0\x01\0", 29);
        exif.append(static_cast<char>(turn)).append(QByteArray(6, '\0'));
        data.insert(2, exif);
        QFile file(place.filePath(QStringLiteral("photo%1.jpg").arg(turn)));
        CHECK(file.open(QIODevice::WriteOnly) && file.write(data) == data.size());
        file.close();
        auto reader = open(("photo" + std::to_string(turn) + ".jpg").c_str());
        for (const int side : {96, 48}) {
            const auto shown = reader.show(0, side, side).value();
            const auto at = [&](int x, int y) { return shown.pixels[y * side / 96 * shown.width + x * side / 96]; };
            CHECK(shown.width == side && shown.height == side * 2 / 3 && !shown.transparent);
            CHECK((at(10, 10) >> 16 & 255) > 240 && (at(84, 10) >> 16 & 255) < 15 && (at(10, 54) >> 16 & 255) < 15 && (at(84, 54) >> 16 & 255) < 15);
        }
    }
    // Damaged files, and one that is too large, give an error.
    {
        QFile whole(place.filePath(QStringLiteral("logo.png")));
        CHECK(whole.open(QIODevice::ReadOnly));
        const QByteArray data = whole.readAll();
        for (const qsizetype size : {qsizetype{9}, data.size() / 2}) {
            QFile cut(place.filePath(QStringLiteral("cut.png")));
            CHECK(cut.open(QIODevice::WriteOnly) && cut.write(data.left(size)) == size);
            cut.close();
            auto reader = VideoReader::open(path("cut.png"), 0);
            bool read = false;
            if (reader) {
                auto opened = std::move(reader).value();
                read = bool(opened.show(0, 64, 64));
            }
            CHECK(!read || size != 9); // Windows can show the first part of a picture
        }
        ReadLimits small;
        small.pixels = 2047;
        CHECK(probe(path("logo.png"), {}, small).error() == Error::LimitReached);
    }

    {
        QImage large(6000, 4000, QImage::Format_RGB32);
        for (int y = 0; y < 4000; ++y)
            for (int x = 0; x < 6000; ++x) large.setPixel(x, y, 0xff000000u | static_cast<QRgb>((x * 7 ^ y * 5) & 255) << 8 | static_cast<QRgb>(x * y >> 12 & 255));
        CHECK(large.save(place.filePath(QStringLiteral("large.jpg"))));
        QElapsedTimer timer;
        timer.start();
        auto reader = open("large.jpg");
        CHECK(reader.show(0, 1920, 1080).value().width == 1620);
        std::printf("A photo of 24 megapixels: %lld ms\n", static_cast<long long>(timer.elapsed()));
    }

    // In a project, through the process that reads files.
    QTemporaryDir folder;
    Editor other(files);
    CHECK(other.createProject(QUrl::fromLocalFile(folder.path())));
    const auto import = [&](const char* name) {
        const auto revision = other.sequence();
        CHECK(other.importMedia({QUrl::fromLocalFile(place.filePath(QString::fromUtf8(name)))}));
        CHECK(QTest::qWaitFor([&] { return !other.importing(); }, 20000));
        CHECK(other.sequence() != revision);
    };
    import("photo6.jpg");
    const auto first = other.sequence();
    CHECK(first->width == 1920 && first->height == 1080 && first->rate == Rational{30});
    const auto clipOf = [&](std::size_t track, std::size_t index) { return other.sequence()->tracks[track]->clips[index]; };
    std::size_t line = 0;
    while (other.sequence()->tracks[line]->clips.empty()) ++line;
    // Five seconds, in its own size, and it can become longer at both ends.
    CHECK(clipOf(line, 0).frames == (Range{0, 150}) && clipOf(line, 0).placement.scale == Rational(59, 1000));
    import("logo.png");
    const Clip shortLogo = clipOf(line, 1);
    CHECK(shortLogo.frames == (Range{150, 300}) && shortLogo.placement.scale == Rational(33, 1000));
    CHECK(other.apply(TrimTail{shortLogo.id, 8700}));
    CHECK(clipOf(line, 1).frames.end == 9000);
    CHECK(shortLogo.sourceIn == Rational{0} && other.sequence()->assets.at(shortLogo.asset).start == Rational{-86400});

    // On the canvas: red, and nothing where the logo is transparent.
    const auto plan = *Plan::compile(*other.sequence(), {0, 9000}).value();
    Renderer renderer;
    const QSize canvas(1920, 1080);
    const auto wanted = Renderer::targets(*other.sequence(), plan, 8000, canvas, [&](const Asset& asset) { return other.mediaPath(asset); }, other.looks());
    const auto layers = renderer.visible(wanted, canvas, {});
    CHECK(layers.problem.isEmpty() && layers.pictures.size() == 1 && layers.pictures[0].image->transparent);
    const auto drawn = Renderer::draw(layers, canvas);
    const auto on = [&](int x, int y) { return drawn->pixels[static_cast<std::size_t>(y * 1920 + x)] & 0xffffff; };
    CHECK(on(945, 540) == 0xff0000 && on(975, 540) == 0 && on(900, 540) == 0);
}

// Font, bold and outline of the selected text, in the panel and in the picture.
void looksOfLetters(Editor& editor, Timeline& timeline, QQuickWindow& window, QPoint text) {
    const auto before = digest(*editor.sequence());
    QTest::mouseClick(&window, Qt::LeftButton, {}, text);
    const QSize canvas(1280, 720);
    const auto draw = [&](const Text& words) {
        Renderer renderer;
        Renderer::Target target;
        target.text = words;
        target.box = canvas;
        const auto image = renderer.write(target);
        CHECK(image);
        return image->pixels;
    };
    const auto count = [](const auto& pixels, auto test) { return std::ranges::count_if(pixels, test); };
    const auto inked = [](std::uint32_t pixel) { return pixel >> 24 > 128; };
    const Text plain{"Il fait beau et chaud au bord de la mer\nHHH", Rational(3, 20), 0xffffff};
    Text bold = plain, other = plain, edged = plain;
    bold.bold = true;
    other.font = "Consolas";
    edged.outline = Rational(1, 10);
    edged.outlineColor = 0xff0000;
    const auto usual = draw(plain), thick = draw(bold), drawn = draw(edged);
    CHECK(count(thick, inked) > count(usual, inked) * 11 / 10 && draw(other) != usual);
    // The letters stay as they were, and red goes 11 pixels around them on every side.
    const auto at = [&](const auto& pixels, int x, int y) {
        return x < 0 || y < 0 || x >= canvas.width() || y >= canvas.height() ? 0u : pixels[static_cast<std::size_t>(y) * 1280 + static_cast<std::size_t>(x)];
    };
    int left = 1280, right = 0, top = 720, bottom = 0, outerLeft = 1280, outerRight = 0, outerTop = 720, outerBottom = 0;
    for (int y = 0; y < 720; ++y)
        for (int x = 0; x < 1280; ++x) {
            if (at(usual, x, y) >> 24 == 255) CHECK(at(drawn, x, y) == 0xffffffff);
            if (inked(at(usual, x, y))) left = std::min(left, x), right = std::max(right, x), top = std::min(top, y), bottom = std::max(bottom, y);
            if (inked(at(drawn, x, y))) outerLeft = std::min(outerLeft, x), outerRight = std::max(outerRight, x), outerTop = std::min(outerTop, y), outerBottom = std::max(outerBottom, y);
        }
    std::printf("outline of 10.8 pixels: %d left, %d right, %d above, %d below\n", left - outerLeft, outerRight - right, top - outerTop, outerBottom - bottom);
    for (const int wide : {left - outerLeft, outerRight - right, top - outerTop, outerBottom - bottom}) CHECK(wide >= 10 && wide <= 12);
    CHECK(count(drawn, [](std::uint32_t pixel) { return pixel == 0xffff0000; }) > 10'000);

    const auto item = [&](const char* name) {
        auto* found = named(window.contentItem(), QString::fromUtf8(name));
        CHECK(found && found->isVisible());
        return found;
    };
    CHECK(item("font")->property("displayText") == QStringLiteral("Segoe UI"));
    CHECK(QMetaObject::invokeMethod(item("bold"), "click"));
    timeline.setText(QStringLiteral("outline"), 12);
    timeline.setText(QStringLiteral("outlineColor"), QStringLiteral("#102030"));
    timeline.setText(QStringLiteral("font"), QStringLiteral("Not A Font"));
    CHECK(item("font")->property("displayText") == QStringLiteral("Not A Font (missing)"));
    timeline.setText(QStringLiteral("font"), QStringLiteral("Arial"));
    CHECK(item("font")->property("displayText") == QStringLiteral("Arial") && item("bold")->property("checked").toBool() && item("letterEdge")->property("value") == 120);
    const Text now = editor.sequence()->tracks[1]->clips[0].text;
    CHECK(now.font == "Arial" && now.bold && now.outline == Rational(3, 25) && now.outlineColor == 0x102030);
    QTest::qWait(300);
    CHECK(window.grabWindow().save(QCoreApplication::applicationDirPath() + QStringLiteral("/window-letters.png")));
    timeline.setText(QStringLiteral("font"), QStringLiteral("Segoe UI"));
    CHECK(editor.sequence()->tracks[1]->clips[0].text.font.empty());
    for (int i = 0; i < 6; ++i) CHECK(editor.undo());
    CHECK(digest(*editor.sequence()) == before);
}

// The second start does not read the sound again.
void keepsShapes(const std::filesystem::path& sound, const std::filesystem::path& folder, const Waveforms::Shape& expected) {
    const auto services = mediaServices();
    Waveforms::store() = folder;
    // Whether the shape is right, and how many media processes it took.
    int started = 0;
    mediaServices() = [&] { ++started; return services(); };
    const auto read = [&](int stream = 0) {
        started = 0;
        Waveforms waveforms;
        const auto shape = waveforms.of({sound, stream});
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds{20};
        while (!waveforms.settled() && std::chrono::steady_clock::now() < until) QTest::qWait(5);
        CHECK(waveforms.settled());
        return shape->whole() && shape->first == expected.first && shape->values == expected.values && shape->firstTenth == expected.firstTenth && shape->tenths == expected.tenths;
    };
    const auto stored = [&] {
        std::vector<std::filesystem::path> list;
        for (const auto& entry : std::filesystem::directory_iterator(folder)) list.push_back(entry.path());
        return list;
    };
    CHECK(read() && started == 1 && stored().size() == 1);
    CHECK(read() && started == 0);
    // A damaged one is read again and replaced.
    const auto place = stored()[0];
    QFile damaged(place);
    CHECK(damaged.open(QIODevice::ReadWrite) && damaged.seek(500) && damaged.putChar(77));
    damaged.close();
    CHECK(read() && started == 1 && read() && started == 0);
    CHECK(QFile::resize(QString::fromStdWString(place.wstring()), 60) && read() && started == 1);
    // Another stream, which this file does not have, is not the same sound.
    CHECK(!read(1) && started == 1 && stored().size() == 1);
    // A file that changed is another one.
    const QDateTime time = QFileInfo(sound).lastModified();
    const auto change = [&](const QDateTime& to) {
        QFile file(sound);
        CHECK(file.open(QIODevice::ReadWrite) && file.setFileTime(to, QFileDevice::FileModificationTime));
    };
    change(time.addMSecs(20));
    CHECK(read() && started == 1 && stored().size() == 2);
    QTest::qWait(50); // more than a tick of the clock of the system
    change(time);
    CHECK(read() && started == 0); // used last, so the other one goes first
    const auto size = std::filesystem::file_size(place);
    Waveforms::tidy(folder, 2 * size);
    CHECK(stored().size() == 2);
    { QFile other(folder / "notes.txt"); CHECK(other.open(QIODevice::WriteOnly) && other.write("mine") == 4); }
    Waveforms::tidy(folder, size);
    CHECK(stored().size() == 2 && std::filesystem::exists(place));
    Waveforms::tidy(folder, 0);
    CHECK(stored().size() == 1 && std::filesystem::exists(folder / "notes.txt"));
    Waveforms::store().clear();
    CHECK(read() && started == 1 && stored().size() == 1);
    mediaServices() = services;
}

// The list of the last projects, in a window without one and in one with a project.
void findsRecentProjects(const std::shared_ptr<Files>& files) {
    const QTemporaryDir folder;
    QDir place(folder.path());
    const auto url = [&](const char* name) { return QUrl::fromLocalFile(place.filePath(QString::fromUtf8(name))); };
    QSettings().remove(QStringLiteral("projects/recent"));
    const auto names = [](const Editor& editor) {
        QStringList list;
        for (const QVariant& one : editor.recent()) list.push_back(one.toMap()[QStringLiteral("name")].toString());
        return list.join(QLatin1Char(' '));
    };
    for (const char* name : {"one", "été 2", "three"}) {
        Editor other(files);
        CHECK(place.mkdir(QString::fromUtf8(name)) && other.createProject(url(name)));
    }
    Editor editor(files); // as after a new start
    CHECK(names(editor) == QStringLiteral("three été 2 one"));
    CHECK(!editor.openProject(url("nothing")) && names(editor) == QStringLiteral("three été 2 one"));
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("editor"), QVariant::fromValue(&editor)}});
    QObject::connect(&engine, &QQmlEngine::warnings, [](const auto& list) {
        for (const auto& warning : list) std::fprintf(stderr, "%s\n", qPrintable(warning.toString()));
        CHECK(list.isEmpty());
    });
    engine.load(QUrl::fromLocalFile(QStringLiteral(MAIN_QML)));
    auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
    CHECK(window && QTest::qWaitForWindowExposed(window));
    QTest::qWait(100);
    CHECK(window->grabWindow().save(QCoreApplication::applicationDirPath() + QStringLiteral("/window-recent.png")));
    const auto click = [&](const char* name) {
        auto* item = named(window->contentItem(), QString::fromUtf8(name));
        CHECK(item && item->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, {}, item->mapToScene({item->width() / 2, item->height() / 2}).toPoint());
        QTest::qWait(50);
    };
    click("forget0");
    CHECK(!editor.isOpen() && names(editor) == QStringLiteral("été 2 one") && place.exists(QStringLiteral("three")));
    click("recent1");
    CHECK(editor.isOpen() && editor.name() == QStringLiteral("one") && names(editor) == QStringLiteral("été 2"));
    // The others are behind the button now.
    auto* menu = window->findChild<QObject*>(QStringLiteral("recentMenu"));
    CHECK(menu && menu->property("count") == 7);
    auto* open = window->findChild<QQuickItem*>(QStringLiteral("open"));
    CHECK(open && QMetaObject::invokeMethod(open, "click"));
    QTest::qWait(300);
    CHECK(menu->property("opened").toBool());
    CHECK(window->grabWindow().save(QCoreApplication::applicationDirPath() + QStringLiteral("/window-recent-menu.png")));
    for (int i = 0; i < 4; ++i) QTest::keyClick(window, Qt::Key_Down); // after New, Open and Sample
    QTest::keyClick(window, Qt::Key_Return);
    QTest::qWait(300);
    CHECK(editor.name() == QStringLiteral("été 2") && names(editor) == QStringLiteral("one"));
    // The same folder in other letters is the same project, and one that is away can come back.
    CHECK(editor.openProject(url("ONE")) && names(editor) == QStringLiteral("été 2"));
    CHECK(place.rename(QString::fromUtf8("été 2"), QStringLiteral("away")) && names(editor).isEmpty());
    CHECK(place.rename(QStringLiteral("away"), QString::fromUtf8("été 2")) && names(editor) == QStringLiteral("été 2"));
    // Never a server, and no more than ten. The second path has the same form and does exist.
    QStringList many{QStringLiteral("//server/share/project"), QStringLiteral("\\\\?\\") + QDir::toNativeSeparators(place.filePath(QStringLiteral("three")))};
    CHECK(std::filesystem::is_directory(many[1].toStdWString()));
    for (int i = 0; i < 12; ++i) many.push_back(place.filePath(QStringLiteral("p%1").arg(i)));
    QSettings().setValue(QStringLiteral("projects/recent"), many);
    CHECK(editor.recent().isEmpty() && editor.openProject(url("été 2")) && QSettings().value(QStringLiteral("projects/recent")).toStringList().size() == 10);
}

} // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    QGuiApplication::setFont(QFont(QStringLiteral("Segoe UI"), 9));
    keepFullSpeed(); // a test has no window, so Windows would slow it down
    mediaServices() = [] { return startService(MEDIA_PROGRAM); }; // fails for files with certain names
    qmlRegisterType<Timeline>("LibreStory", 1, 0, "Timeline");
    qmlRegisterType<Preview>("LibreStory", 1, 0, "Preview");
    qmlRegisterType<Player>("LibreStory", 1, 0, "Player");
    qmlRegisterType<Exporter>("LibreStory", 1, 0, "Exporter");
    qmlRegisterType<CurveEditor>("LibreStory", 1, 0, "CurveEditor");
    qmlRegisterType<Histogram>("LibreStory", 1, 0, "Histogram");
    qmlRegisterType<Languages>("LibreStory", 1, 0, "Languages");
    qmlRegisterType<Thumbnail>("LibreStory", 1, 0, "Thumbnail");
    qmlRegisterType<Speech>("LibreStory", 1, 0, "Speech");
    FakeSpeech::Log listener;
    const QTemporaryDir models;
    speechProgram() = argv[0]; // only has to be there
    speechServices() = [&listener] { return std::make_unique<FakeSpeech>(listener); };
    Speech::wanted() = {QStringLiteral("model"), QCryptographicHash::hash("a model", QCryptographicHash::Sha256).toHex(),
                        QUrl(QStringLiteral("https://example.invalid/")), std::filesystem::path(models.path().toStdWString()) / "speech"};
    qmlRegisterUncreatableType<Editor>("LibreStory", 1, 0, "Editor", QString());
    QTemporaryDir first, second, fourth, fifth; // outlive the editor, which locks its project
    const QTemporaryDir own; // not the settings of the person who runs this
    QGuiApplication::setOrganizationName(QStringLiteral("LibreStory"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, own.path());
    const auto files = std::make_shared<FullDisk>();
    Editor editor(files);
    QQmlApplicationEngine engine;
    engine.setInitialProperties({{QStringLiteral("editor"), QVariant::fromValue(&editor)}});
    int warnings = 0;
    QObject::connect(&engine, &QQmlEngine::warnings, [&](const auto& list) {
        for (const auto& warning : list) std::fprintf(stderr, "%s\n", qPrintable(warning.toString()));
        warnings += static_cast<int>(list.size());
    });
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
    // The values of the selected clip lie on tabs.
    const auto tab = [&](const char* name, std::source_location where = std::source_location::current()) {
        const QString wanted = QLatin1String(name) + QStringLiteral("Tab");
        const auto spot = [&] {
            const auto* head = named(window->contentItem(), wanted);
            return head && head->isVisible() ? head->mapToScene({head->width() / 2, head->height() / 2}).toPoint() : QPoint();
        };
        // The tabs of another clip are laid out with the next picture.
        QPoint before;
        for (int still = 0, i = 0; still < 4 && i < 400; ++i) {
            QTest::qWait(10);
            const QPoint now = spot();
            still = !now.isNull() && now == before ? still + 1 : 0;
            before = now;
        }
        QTest::mouseClick(window, Qt::LeftButton, {}, before);
        auto* head = named(window->contentItem(), wanted);
        if (!head || !QTest::qWaitFor([&] { return head->property("current").toBool(); }, 2000)) {
            std::fprintf(stderr, "Line %u: no tab %s\n", static_cast<unsigned>(where.line()), name);
            std::exit(1);
        }
        QTest::qWait(20);
    };
    save("window-empty.png");
    CHECK(window->title() == QStringLiteral("LibreStory") && editor.recent().isEmpty() && editor.name().isEmpty());

    const QUrl folder = QUrl::fromLocalFile(first.path());
    CHECK(!editor.openProject(folder) && !editor.isOpen());
    CHECK(editor.createSample(folder) && editor.saved() && !editor.canUndo());
    CHECK(!editor.createSample(folder)); // refused, and the open project survives
    CHECK(editor.isOpen() && clips(editor, 0).size() == 40);
    CHECK(timeline->trackNames() == QStringList({"V2", "V1", "A1"}));
    const auto start = digest(*editor.sequence());
    CHECK(editor.recent().isEmpty() && editor.name() == QFileInfo(first.path()).fileName() && window->title().startsWith(editor.name() + QStringLiteral(" - ")));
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

    // Drag the edges of the same clip. The linked sound follows, and one drag is one undo.
    const auto trim = [&](std::int64_t frame, int inside, std::int64_t frames) {
        const QPoint grip = at(frame, 0) + QPoint(inside, 0), end = grip + QPoint(static_cast<int>(static_cast<double>(frames) * timeline->zoom()), 0);
        QTest::mousePress(window, Qt::LeftButton, {}, grip);
        QTest::mouseMove(window, (grip + end) / 2);
        QTest::mouseMove(window, end);
        CHECK(digest(*editor.sequence()) == start);
        save("window-trim.png");
        QTest::mouseRelease(window, Qt::LeftButton, {}, end);
    };
    const auto spans = [&](Range range) { return clips(editor, 0)[4].frames == range && clips(editor, 2)[4].frames == range; };
    trim(dragged.frames.end, -2, -15);
    CHECK(spans({dragged.frames.start, dragged.frames.end - 15}));
    CHECK(editor.undo() && digest(*editor.sequence()) == start);
    trim(dragged.frames.start, 2, 12);
    CHECK(spans({dragged.frames.start + 12, dragged.frames.end}) && clips(editor, 0)[4].sourceIn != dragged.sourceIn);
    CHECK(editor.undo() && digest(*editor.sequence()) == start && !editor.canUndo());
    // One frame always stays, and it ends at the neighbor or at the end of the file.
    trim(dragged.frames.end, -2, -400);
    CHECK(spans({dragged.frames.start, dragged.frames.start + 1}) && editor.undo());
    trim(dragged.frames.end, -2, 500);
    CHECK(clips(editor, 0)[4].frames.end > dragged.frames.end && editor.message().isEmpty());
    CHECK(!editor.apply(TrimTail{dragged.id, 1}) && editor.undo() && !editor.canUndo());
    trim(dragged.frames.start, 2, -300); // the clip before it leaves no room
    CHECK(digest(*editor.sequence()) == start && !editor.canUndo());

    // Shift and Delete also closes the gap. The clip on the track above stays.
    QTest::mouseClick(window, Qt::LeftButton, {}, at(dragged.frames.start - 5, 0));
    const auto before = clips(editor, 0)[3].frames;
    const auto overlays = clips(editor, 1);
    QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
    CHECK(clips(editor, 0)[3].id == dragged.id);
    CHECK(clips(editor, 0)[3].frames == (Range{before.start, before.start + dragged.frames.end - dragged.frames.start}));
    CHECK(clips(editor, 2)[3].frames == clips(editor, 0)[3].frames && clips(editor, 1) == overlays);
    const auto closed = digest(*editor.sequence());
    CHECK(editor.undo() && digest(*editor.sequence()) == start && !editor.canUndo());

    // In two steps: leave the gap, then select it with a click and close it.
    QTest::mouseClick(window, Qt::LeftButton, {}, at(before.start + 5, 0));
    CHECK(timeline->selected() && !timeline->gapSelected());
    QTest::keyClick(window, Qt::Key_Delete);
    CHECK(clips(editor, 0)[3].frames == dragged.frames && !timeline->gapSelected());
    QTest::mouseClick(window, Qt::LeftButton, {}, at(before.start + 5, 0));
    CHECK(!timeline->selected() && timeline->gapSelected());
    const QImage selectedGap = window->grabWindow(); // color() reads an older one
    CHECK(selectedGap.pixelColor(at(before.start + 25, 0) * selectedGap.devicePixelRatio()) == QColor(0x3a, 0x43, 0x4e));
    save("window-gap.png");
    QTest::keyClick(window, Qt::Key_Delete);
    CHECK(digest(*editor.sequence()) == closed && !timeline->gapSelected());
    CHECK(editor.undo() && !timeline->gapSelected()); // it is not selected again
    QTest::mouseClick(window, Qt::LeftButton, {}, at(clips(editor, 0).back().frames.end + 10, 0));
    CHECK(!timeline->gapSelected()); // nothing follows
    CHECK(editor.undo() && digest(*editor.sequence()) == start && !editor.canUndo());

    // Drag the handles of the fades. They exist on the selected clip only, and belong to one clip.
    const auto fade = [&](std::int64_t frame, int inside, std::int64_t frames, bool release = true) {
        const QPoint knob = at(frame, 0) + QPoint(inside, -13), end = knob + QPoint(static_cast<int>(static_cast<double>(frames) * timeline->zoom()), 0);
        QTest::mousePress(window, Qt::LeftButton, {}, knob);
        QTest::mouseMove(window, (knob + end) / 2);
        QTest::mouseMove(window, end);
        if (release) QTest::mouseRelease(window, Qt::LeftButton, {}, end);
    };
    const auto faded = [&](std::int64_t in, std::int64_t out) { return clips(editor, 0)[4].levels == Levels{Rational{1}, in, out}; };
    const std::int64_t whole = dragged.frames.end - dragged.frames.start;
    QTest::mouseClick(window, Qt::LeftButton, {}, at(30, 0)); // another clip
    fade(dragged.frames.start, 4, 25);
    CHECK(faded(0, 0) && clips(editor, 0)[4].frames.start == dragged.frames.start + 25 && editor.undo());
    fade(dragged.frames.start, 4, 25);
    CHECK(faded(25, 0) && clips(editor, 0)[4].frames == dragged.frames && clips(editor, 2)[4].levels == Levels{});
    fade(dragged.frames.end, -4, -30, false);
    CHECK(faded(25, 0)); // nothing changes before the release
    save("window-fade-drag.png");
    QTest::mouseRelease(window, Qt::LeftButton, {}, at(dragged.frames.end - 30, 0) + QPoint(-4, -13));
    CHECK(faded(25, 30));
    fade(dragged.frames.start + 25, 4, 400); // up to the other fade
    CHECK(faded(whole - 30, 30));
    fade(dragged.frames.end - 30, 4, -400); // the handle of the fade in lies here
    CHECK(faded(0, 30));
    fade(dragged.frames.end - 30, -4, -400);
    CHECK(faded(0, whole) && editor.message().isEmpty());
    fade(dragged.frames.start, 4, 400); // both handles lie here, and only this fade can shrink
    CHECK(faded(0, 0));
    for (int i = 0; i < 6; ++i) CHECK(editor.undo());
    CHECK(digest(*editor.sequence()) == start && !editor.canUndo());

    // A drag onto a neighbor is refused and explained.
    QTest::mousePress(window, Qt::LeftButton, {}, at(70, 0));
    QTest::mouseMove(window, at(100, 0));
    QTest::mouseRelease(window, Qt::LeftButton, {}, at(100, 0));
    CHECK(digest(*editor.sequence()) == start && !editor.message().isEmpty());

    // Dragged edges hold on to what is near, and one drag is still one undo. At this
    // zoom, eight frames are in reach.
    CHECK(timeline->zoom() == 1);
    const auto pullTo = [&](std::int64_t frame, int inside, int frames, Qt::KeyboardModifiers keys = {}, std::int64_t held = -1) {
        const QPoint begin = at(frame, 0) + QPoint(inside, 0), end = begin + QPoint(frames, 0);
        QTest::mousePress(window, Qt::LeftButton, keys, begin);
        for (const QPoint& point : {(begin + end) / 2, end}) {
            QMouseEvent move(QEvent::MouseMove, point, window->mapToGlobal(point), Qt::NoButton, Qt::LeftButton, keys);
            QCoreApplication::sendEvent(window, &move);
        }
        CHECK(timeline->snapped() == held && digest(*editor.sequence()) == start);
        if (held >= 0) { // a line shows it on all tracks
            const QImage shown = save("window-snap.png");
            CHECK(shown.pixelColor((at(held, 1) + QPoint(1, 18)) * shown.devicePixelRatio()) == QColor(0x65, 0xc7, 0xff));
        }
        QTest::mouseRelease(window, Qt::LeftButton, keys, end);
        CHECK(timeline->snapped() == -1);
    };
    const auto shifted = [&](std::int64_t head, std::int64_t tail) {
        const bool right = spans({dragged.frames.start + head, dragged.frames.end + tail});
        return right && editor.undo() && digest(*editor.sequence()) == start && !editor.canUndo();
    };
    const std::int64_t begins = dragged.frames.start, ends = dragged.frames.end;
    timeline->goTo(ends + 16); // in the gap of 30 frames
    pullTo(begins + 60, 0, 12, {}, ends + 16); // the end of the clip, to the playhead
    CHECK(timeline->playhead() == ends + 16 && shifted(16, 16)); // the drag left it there
    pullTo(begins + 60, 0, 21, {}, ends + 16); // from the other side
    CHECK(shifted(16, 16));
    pullTo(begins + 60, 0, 12, Qt::ShiftModifier);
    CHECK(shifted(12, 12));
    pullTo(ends, -2, 12, {}, ends + 16); // the edge alone
    CHECK(shifted(0, 16));
    timeline->goTo(begins + 40);
    pullTo(begins, 2, 45, {}, begins + 40);
    CHECK(shifted(40, 0));
    timeline->goTo(begins + 20);
    timeline->setMarkIn();
    timeline->goTo(0);
    pullTo(begins, 2, 17, {}, begins + 20);
    CHECK(shifted(20, 0));
    timeline->clearMarks();
    // A neighbor. The clips that move along are not in the way.
    const auto next = clips(editor, 0)[5].frames;
    pullTo(begins + 60, 0, static_cast<int>(next.start - ends) - 5, {}, next.start);
    CHECK(shifted(next.start - ends, next.start - ends));
    pullTo(begins + 60, 0, 12); // nothing is near
    CHECK(shifted(12, 12));
    timeline->goTo(ends + 26); // four frames before the neighbor, and the nearest wins
    pullTo(begins + 60, 0, 25, {}, ends + 26);
    CHECK(shifted(26, 26));
    timeline->goTo(begins + 14); // near where the start would be, but only the end moves
    pullTo(ends, -2, 12);
    CHECK(shifted(0, 12));
    timeline->goTo(begins - 5); // the neighbor is in the way, so nothing holds
    pullTo(begins, 2, -12);
    CHECK(digest(*editor.sequence()) == start && !editor.canUndo());
    // An edge does not hold on to where it was.
    const QPoint tailEdge = at(ends, 0) - QPoint(2, 0);
    QTest::mousePress(window, Qt::LeftButton, {}, tailEdge);
    for (const int x : {8, 15, 5}) QTest::mouseMove(window, tailEdge + QPoint(x, 0));
    CHECK(timeline->snapped() == -1);
    QTest::mouseRelease(window, Qt::LeftButton, {}, tailEdge + QPoint(5, 0));
    CHECK(shifted(0, 5));

    // Zoom keeps the frame under the pointer in place.
    const QPointF pointer = at(200, 0);
    QWheelEvent wheel(pointer, window->mapToGlobal(pointer), {}, {0, 120}, Qt::NoButton, Qt::ControlModifier,
                      Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(window, &wheel);
    CHECK(timeline->zoom() > 1.1 && std::abs(at(200, 0).x() - pointer.x()) <= 1);

    // A full disk keeps the edit and says so. The next save catches up.
    files->full = true;
    QTest::mouseClick(window, Qt::LeftButton, {}, at(70, 0)); // the zoom moved frame 30 out of view
    QTest::keyClick(window, Qt::Key_Delete);
    CHECK(clips(editor, 0).size() == 39 && !editor.saved() && !editor.message().isEmpty());
    files->full = false;
    QTest::keyClick(window, Qt::Key_S, Qt::ControlModifier);
    CHECK(editor.saved());
    const auto last = digest(*editor.sequence());

    CHECK(editor.createSample(QUrl::fromLocalFile(second.path()))); // releases the first project
    CHECK(editor.openProject(folder) && digest(*editor.sequence()) == last && !editor.canUndo());
    CHECK(window->minimumWidth() == 780);
    window->resize(780, 480);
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
    const auto onScreen = [&](std::source_location where = std::source_location::current()) {
        wait([&] { return preview->settled(); }, where);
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
    const auto goTo = [&](std::int64_t frame, std::source_location where = std::source_location::current()) {
        timeline->goTo(frame);
        const int shownNumber = onScreen(where);
        if (shownNumber != frame && !preview->message().isEmpty()) std::fprintf(stderr, "frame %lld shows %d, %s\n", static_cast<long long>(frame), shownNumber, qPrintable(preview->message()));
        return shownNumber;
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
    mux(file("project/media/both.mkv"), {file("picture.mkv"), file("sound.wav")});
    const QUrl both = QUrl::fromLocalFile(place.filePath(QStringLiteral("project/media/été 1.mkv")));
    CHECK(QFile::rename(place.filePath(QStringLiteral("project/media/both.mkv")), both.toLocalFile()));

    CHECK(editor.createProject(url("project")) && editor.sequence()->rate == Rational{30});
    CHECK(editor.importMedia({both}) && editor.importing() && !editor.importMedia({both}));
    wait([&] { return !editor.importing(); });
    CHECK(editor.saved() && editor.canUndo() && editor.sequence()->rate == Rational(30000, 1001));
    CHECK(editor.sequence()->width == 320 && editor.sequence()->height == 176);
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

    // While playing, a finished picture is shown at once, without the worker.
    preview->setPlaying(true);
    for (int frame = 21; frame < 40; ++frame) {
        wait([&] { return preview->prepared() == 8; });
        timeline->goTo(frame);
        CHECK(preview->settled() && preview->shownFrame() == frame && preview->message().isEmpty());
        if (frame % 6 == 0) CHECK(onScreen() == frame);
    }
    // Not after an edit, or a jump past it.
    wait([&] { return preview->prepared() == 8; });
    CHECK(editor.apply(SlipClip{clips(editor, 0)[0].id, Rational{0}}) && editor.apply(TrimHead{clips(editor, 0)[0].id, 10}) && editor.apply(MoveClip{clips(editor, 0)[0].id, -10}));
    timeline->goTo(40);
    CHECK(onScreen() == 50 && editor.undo() && editor.undo() && onScreen() == 40);
    wait([&] { return preview->prepared() == 8; });
    CHECK(goTo(60) == 60);
    preview->setPlaying(false);
    CHECK(goTo(61) == 61 && preview->prepared() == 0);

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

    // A decoder that crashes is an error message. The editor and the preview go on.
    for (const char* fault : {"crash.mkv", "garbage.mkv"}) {
        CHECK(QFile::copy(both.toLocalFile(), place.filePath(QLatin1String(fault))));
        CHECK(editor.importMedia({url(fault)}));
        wait([&] { return !editor.importing(); });
        CHECK(editor.message().contains(QStringLiteral("decoder stopped")) && digest(*editor.sequence()) == kept);
        CHECK(goTo(33) == 33);
    }
    // One crash during the preview is not even visible.
    CHECK(QFile::copy(both.toLocalFile(), place.filePath(QStringLiteral("once.mkv"))));
    CHECK(QFile::copy(both.toLocalFile(), place.filePath(QStringLiteral("once.mkv.mark"))));
    CHECK(place.mkdir(QStringLiteral("crashes")) && editor.createProject(url("crashes")));
    CHECK(editor.importMedia({url("once.mkv")}));
    wait([&] { return !editor.importing(); });
    const auto crashed = std::filesystem::path(place.filePath(QStringLiteral("once.mkv.mark")).toStdWString());
    CHECK(onScreen() == 0 && std::filesystem::remove(crashed) && openMark(crashed));
    CHECK(editor.openProject(folder) && editor.openProject(url("crashes"))); // opens the file again
    CHECK(goTo(4) == 4 && preview->message().isEmpty());
    CHECK(std::filesystem::file_size(crashed) > 0); // it did crash
    CHECK(editor.openProject(url("project")) && digest(*editor.sequence()) == kept);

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

    // Playback. The test moves the clock of the sound device.
    auto* player = window->findChild<Player*>();
    CHECK(player && !player->playing());
    CHECK(place.mkdir(QStringLiteral("play")));
    AudioFixture noise;
    for (std::int64_t i = 0; i < 2 * 144144; ++i) noise.samples.push_back(static_cast<float>(i * 7919 % 20011 - 10005) / 32768.f);
    write(file("noise.wav"), noise); // as long as the picture
    mux(file("play/both.mkv"), {file("picture.mkv"), file("noise.wav")});
    CHECK(place.mkdir(QStringLiteral("played")) && editor.createProject(url("played")));
    CHECK(editor.importMedia({url("play/both.mkv")}));
    wait([&] { return !editor.importing(); });
    CHECK(clips(editor, 0)[0].frames == (Range{0, 90}) && clips(editor, 1)[0].frames == (Range{0, 90}));
    Speaker speaker;
    const auto fake = [&](int rate, const std::string& id) {
        CHECK(rate == 48000 && id.empty());
        return std::make_unique<FakeOutput>(speaker);
    };
    Player::setOutputs(fake, std::chrono::minutes{5}); // the clock often stands still here
    // What was queued is the sound of the file from this sample on.
    const auto heard = [&](std::int64_t sample, std::int64_t count) {
        wait([&] {
            const std::lock_guard lock(speaker.mutex);
            return static_cast<std::int64_t>(speaker.heard.size() / 2) >= count;
        });
        const std::lock_guard lock(speaker.mutex);
        for (std::int64_t i = 0; i < count * 2; ++i)
            CHECK(speaker.heard[static_cast<std::size_t>(i)] == std::lrint(noise.samples[static_cast<std::size_t>(sample * 2 + i)] * 32768.f));
    };
    const auto starts = [&](int times) { wait([&] { return speaker.opened == times && speaker.running; }); };
    timeline->goTo(10);
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(player->playing());
    starts(1);
    heard(16016, 8192);
    CHECK(timeline->playhead() == 10 && player->left() == 0 && player->right() == 0); // nothing was played yet
    const auto start10 = 16016;
    for (const int frame : {11, 12, 13, 20, 47, 48, 49}) {
        const auto due = *sampleBoundary(frame, editor.sequence()->rate, 48000) - start10;
        speaker.played = due - 1;
        wait([&] { return timeline->playhead() >= frame - 1; });
        QTest::qWait(60); // and it stays there
        CHECK(timeline->playhead() == frame - 1);
        speaker.played = due;
        wait([&] { return timeline->playhead() == frame; });
        CHECK(onScreen() == frame);
    }
    // The meter shows the peak of the noise, and nothing had to be lowered.
    wait([&] { return player->left() > 0; });
    CHECK(player->left() < .306 && player->right() < .306 && !player->limited());
    heard(16016, speaker.played + 4096);
    CHECK(speaker.opened == 1 && player->message().isEmpty() && editor.save() && player->playing());

    // A click and an edit continue from the new place. Space pauses there.
    QTest::mouseClick(window, Qt::LeftButton, {}, at(30, 0));
    starts(2);
    heard(48048, 4096);
    CHECK(editor.apply(SplitClip{clips(editor, 1)[0].id, 60}));
    starts(3);
    heard(48048, 8192);
    speaker.played = 1602;
    wait([&] { return timeline->playhead() == 31; });
    QTest::keyClick(window, Qt::Key_Space);
    CHECK(!player->playing() && !speaker.running && player->left() == 0 && !player->limited());
    speaker.played = 9999;
    QTest::qWait(30);
    CHECK(timeline->playhead() == 31 && onScreen() == 31);

    // It stops after the last frame, and then starts over.
    timeline->goTo(88);
    player->play();
    starts(4);
    speaker.played = 3203;
    wait([&] { return !player->playing(); });
    CHECK(timeline->playhead() == 90 && !speaker.running);
    player->play();
    starts(5);
    heard(0, 8192);
    CHECK(timeline->playhead() == 0);

    // Ten times as loud: lowered to full scale, and the lamp says so.
    player->pause();
    CHECK(editor.apply(PlaceClip{clips(editor, 1)[0].id, {}, Levels{Rational{10}, 0, 0}}));
    player->play();
    starts(6);
    wait([&] { const std::lock_guard lock(speaker.mutex); return speaker.heard.size() >= 8192; });
    QTest::qWait(100);
    CHECK(!player->limited()); // queued, but not heard
    speaker.played = 1500;
    wait([&] { return player->limited(); });
    CHECK(player->left() > .9 && player->left() <= 1);
    save("window-meter.png");
    CHECK(named(window->contentItem(), QStringLiteral("meter")));
    player->pause();
    CHECK(editor.undo() && !player->limited());
    timeline->goTo(0);
    player->play();
    starts(7);

    // The device stops counting: the system clock takes over, and says so.
    speaker.played = 1700;
    wait([&] { return timeline->playhead() == 1; });
    player->pause();
    Player::setOutputs(fake, std::chrono::milliseconds{300});
    player->play();
    starts(8);
    wait([&] { return timeline->playhead() > 10; });
    CHECK(player->message().contains(QStringLiteral("No sound device")));
    // Opening another project stops and releases the files.
    CHECK(editor.openProject(folder) && !player->playing() && player->message().isEmpty());
    wait([&] { return QFile::rename(place.filePath(QStringLiteral("play/both.mkv")), place.filePath(QStringLiteral("play/gone.mkv"))); });
    CHECK(editor.openProject(url("played")));
    player->play();
    starts(9);
    wait([&] { return player->message().contains(QStringLiteral("both.mkv")); });
    player->pause();
    CHECK(QFile::rename(place.filePath(QStringLiteral("play/gone.mkv")), place.filePath(QStringLiteral("play/both.mkv"))));

    // Another device: chosen in the window, kept for the next start, and replaced by the default one when it is gone.
    {
        std::vector<SoundDevice> connected{{"desk", "Speakers"}, {"head", "Headset été"}};
        std::vector<std::string> asked; // only read while the worker waits
        const auto open = [&](int, const std::string& id) -> std::unique_ptr<SoundOutput> {
            asked.push_back(id);
            if (!id.empty() && std::none_of(connected.begin(), connected.end(), [&](const SoundDevice& d) { return d.id == id; })) return nullptr;
            return std::make_unique<FakeOutput>(speaker);
        };
        Player::setOutputs(open, std::chrono::milliseconds{300}, [&] { return connected; });
        CHECK(editor.openProject(folder) && editor.openProject(url("played")) && goTo(0) == 0);
        auto* choice = window->findChild<QQuickItem*>(QStringLiteral("soundDevice"));
        CHECK(choice && choice->isVisible());
        CHECK(choice->property("displayText") == QStringLiteral("Default sound device"));
        CHECK(QMetaObject::invokeMethod(choice, "refresh") && choice->property("count") == 3);
        CHECK(choice->setProperty("currentIndex", 2) && QMetaObject::invokeMethod(choice, "activated", Q_ARG(int, 2)));
        CHECK(player->device() == QStringLiteral("head") && choice->property("displayText") == QStringLiteral("Headset été"));
        CHECK(Player().device() == QStringLiteral("head")); // the next start
        save("window-device.png");
        player->play();
        starts(10);
        CHECK(asked == std::vector<std::string>{"head"} && player->message().isEmpty());
        // A change while it plays goes on from the same place.
        player->setDevice(QStringLiteral("desk"));
        starts(11);
        CHECK(asked.back() == "desk" && player->playing());
        // Its clock stops: the default device goes on, and the window says so.
        connected.erase(connected.begin());
        starts(12);
        wait([&] { return player->message().contains(QStringLiteral("Speakers is not available")); });
        CHECK(asked.back().empty() && player->playing());
        player->pause();
        player->play();
        starts(13);
        CHECK(asked.size() == 5 && asked[3] == "desk" && asked[4].empty());
        player->pause();
        CHECK(QMetaObject::invokeMethod(choice, "refresh") && choice->property("displayText") == QStringLiteral("Speakers (not connected)"));
        player->setDevice(QStringLiteral("nothing"));
        CHECK(player->device() == QStringLiteral("desk"));
        player->setDevice({});
        CHECK(player->device().isEmpty() && Player().device().isEmpty() && QMetaObject::invokeMethod(choice, "refresh") && choice->property("count") == 2);
    }

    // In real time without a device: every picture is shown, in order.
    CHECK(editor.openProject(folder) && editor.openProject(url("played")));
    Player::setOutputs([](int, const std::string&) { return nullptr; }, std::chrono::seconds{2}, [] { return std::vector<SoundDevice>{}; }); // the lists above are gone
    CHECK(goTo(0) == 0);
    std::vector<qint64> order;
    int blank = 0;
    const auto listening = QObject::connect(preview, &Preview::shown, [&] {
        if (order.empty() || order.back() != preview->shownFrame()) order.push_back(preview->shownFrame());
        blank += preview->shownFrame() < 90 && !preview->message().isEmpty();
    });
    QElapsedTimer elapsed;
    elapsed.start();
    player->play();
    wait([&] { return !player->playing(); });
    std::printf("Real time: %zu of 90 frames shown in %lld ms\n", order.size() - 1, elapsed.elapsed());
    QObject::disconnect(listening);
    CHECK(std::is_sorted(order.begin(), order.end()) && blank == 0 && elapsed.elapsed() >= 3000 && player->interruptions() == 0);
    save("window-played.png");

    // Copies, with the keys.
    {
        Sequence blankOne;
        blankOne.rate = Rational(30000, 1001);
        blankOne.width = fixtureWidth;
        blankOne.height = fixtureHeight;
        Session base = *Session::restore(blankOne, 1, 1);
        const AssetId take = *base.addAsset({Rational{0}, Rational(90 * 1001, 30000), file("play/both.mkv").generic_string(), 0});
        const AssetId voice = *base.addAsset({Rational{0}, Rational(90 * 1001, 30000), file("play/both.mkv").generic_string(), 1});
        const TrackId v1 = base.addTrack(TrackKind::Video), v2 = base.addTrack(TrackKind::Video), a1 = base.addTrack(TrackKind::Audio);
        const LinkId pair = base.newLink();
        Clip title{{}, {}, take, {10, 20}, Rational{0}, Rational{1}, false};
        title.text.content = "Title";
        Clip said{{}, pair, voice, {0, 60}, Rational{0}, Rational{1}, false};
        said.levels.volume = Rational(1, 2);
        CHECK(base.apply(base.revision(), std::vector<InsertClip>{{v1, {{}, pair, take, {0, 60}, Rational{0}, Rational{1}, false}}, {v2, title}, {a1, said}}));
        CHECK(place.mkdir(QStringLiteral("pasted")));
        CHECK(ProjectStore::create(files, file("pasted"), base));
        CHECK(editor.openProject(url("pasted")));
        const auto press = [&](Qt::Key key) { QTest::keyClick(window, key, Qt::ControlModifier); };
        const auto alike = [](Clip one, const Clip& other, std::int64_t later) {
            one.id = other.id;
            one.link = other.link;
            one.frames = {one.frames.start + later, one.frames.end + later};
            return one == other;
        };
        timeline->forceActiveFocus();
        const std::uint64_t fresh = digest(*editor.sequence());
        press(Qt::Key_V); // nothing to paste
        CHECK(!timeline->canPaste() && digest(*editor.sequence()) == fresh);
        // A picture takes its sound along. After the last clip there is room on their tracks.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(30, 0));
        press(Qt::Key_C);
        CHECK(timeline->canPaste() && digest(*editor.sequence()) == fresh);
        timeline->goTo(60);
        press(Qt::Key_V);
        CHECK(timeline->playhead() == 120);
        press(Qt::Key_V); // the next one follows
        CHECK(editor.saved() && editor.sequence()->tracks.size() == 3 && timeline->playhead() == 180);
        CHECK(clips(editor, 0).size() == 3 && clips(editor, 1).size() == 1 && clips(editor, 2).size() == 3);
        for (const std::size_t i : {1u, 2u}) {
            for (const std::size_t track : {0u, 2u}) CHECK(alike(clips(editor, track)[0], clips(editor, track)[i], static_cast<std::int64_t>(i) * 60));
            CHECK(clips(editor, 0)[i].link && clips(editor, 0)[i].link == clips(editor, 2)[i].link && clips(editor, 0)[i].link != clips(editor, 0)[i - 1].link);
        }
        CHECK(timeline->selected() == clips(editor, 0)[2].id && timeline->selection()[QStringLiteral("count")] == 2);
        CHECK(editor.undo() && editor.undo() && digest(*editor.sequence()) == fresh);
        // Over other clips: nothing is replaced, and the title stays above its picture.
        press(Qt::Key_A);
        press(Qt::Key_C);
        timeline->goTo(30);
        press(Qt::Key_V);
        const auto now = editor.sequence();
        CHECK(now->tracks.size() == 5 && clips(editor, 0).size() == 1 && clips(editor, 2).size() == 1 && clips(editor, 1).size() == 2);
        CHECK(alike(clips(editor, 0)[0], clips(editor, 1)[1], 30) && now->tracks[3]->kind == TrackKind::Video && now->tracks[4]->kind == TrackKind::Audio);
        CHECK(alike(clips(editor, 2)[0], clips(editor, 4)[0], 30) && alike(clips(editor, 1)[0], clips(editor, 3)[0], 30));
        CHECK(timeline->selection()[QStringLiteral("count")] == 3 && timeline->playhead() == 90);
        save("window-paste.png");
        CHECK(editor.undo());
        // Cut and pasted at the same place, on a track that is locked later, and without sound.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(15, 1));
        const Clip old = clips(editor, 1)[0];
        press(Qt::Key_X);
        CHECK(clips(editor, 1).empty() && timeline->canPaste());
        timeline->goTo(10);
        press(Qt::Key_V);
        CHECK(clips(editor, 1).size() == 1 && alike(old, clips(editor, 1)[0], 0) && timeline->playhead() == 20);
        CHECK(editor.setState(v2, {.locked = true}));
        press(Qt::Key_V);
        CHECK(clips(editor, 1).size() == 1 && clips(editor, 3).size() == 1 && clips(editor, 3)[0].frames == (Range{20, 30}));
        CHECK(editor.setState(a1, {.muted = true}));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(40, 2));
        press(Qt::Key_C);
        timeline->goTo(30);
        press(Qt::Key_V); // the free sound track is not muted, so it is not used
        CHECK(clips(editor, 4).empty() && editor.sequence()->tracks.size() == 6 && editor.sequence()->tracks[5]->state.muted && clips(editor, 5).size() == 1);
        // A crossfade needs the clip before it.
        CHECK(editor.setState(a1, {}) && editor.apply(SplitClip{clips(editor, 0)[0].id, 30}));
        Levels soft = clips(editor, 2)[1].levels;
        soft.crossfade = 5;
        CHECK(editor.apply(PlaceClip{clips(editor, 2)[1].id, {}, soft}));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(50, 2));
        press(Qt::Key_C);
        timeline->goTo(200);
        press(Qt::Key_V);
        CHECK(clips(editor, 2).back().frames == (Range{200, 230}) && clips(editor, 2).back().levels.crossfade == 0 && clips(editor, 2)[1].levels.crossfade == 5);
        press(Qt::Key_A);
        press(Qt::Key_C);
        timeline->goTo(300);
        press(Qt::Key_V);
        CHECK(clips(editor, 2)[4].frames == (Range{330, 360}) && clips(editor, 2)[4].levels.crossfade == 5);
        // Only the settings, for both clips of a linked pair.
        CHECK(editor.apply(SetGrade{{clips(editor, 0)[0].id}, {Rational(1, 4), {}, {}, {}}}));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(15, 0));
        press(Qt::Key_C);
        const Clip pictureTo = clips(editor, 0).back(), soundTo = clips(editor, 2).back();
        CHECK(pictureTo.grade == Grade{} && pictureTo.link && pictureTo.link == soundTo.link);
        CHECK(editor.apply(SetVolume{{soundTo.id}, Rational{2}}));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(static_cast<int>(pictureTo.frames.start) + 5, 0));
        CHECK(timeline->selected() == pictureTo.id);
        const auto several = clips(editor, 0).size();
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        CHECK(clips(editor, 0).size() == several && clips(editor, 0).back().grade.brightness == Rational(1, 4) && clips(editor, 2).back().levels.volume == Rational(1, 2));
        CHECK(clips(editor, 0).back().frames == pictureTo.frames && editor.saved() && editor.message().contains(QStringLiteral("2")));
        QTest::keyClick(window, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        CHECK(editor.message().contains(QStringLiteral("Nothing to change")) && clips(editor, 0).size() == several);
        // Another project has other files.
        CHECK(editor.openProject(folder) && !timeline->canPaste());
    }

    // Text above a picture, written in the panel.
    {
        Sequence empty;
        empty.rate = Rational(30000, 1001);
        empty.width = fixtureWidth;
        empty.height = fixtureHeight;
        Session base = *Session::restore(empty, 1, 1);
        const AssetId film = *base.addAsset({Rational{0}, Rational(90 * 1001, 30000), file("picture.mkv").generic_string(), 0});
        CHECK(base.apply(base.revision(), std::vector<InsertClip>{{base.addTrack(TrackKind::Video), {{}, {}, film, {0, 60}, Rational{0}, Rational{1}, false}}}));
        CHECK(place.mkdir(QStringLiteral("titles")));
        CHECK(ProjectStore::create(files, file("titles"), base));
        CHECK(editor.openProject(url("titles")));
        CHECK(goTo(10) == 10);
        const auto part = [&](const QImage& all) {
            const QRectF area = preview->mapRectToScene(preview->canvas());
            return all.copy(QRectF(area.topLeft() * all.devicePixelRatio(), area.size() * all.devicePixelRatio()).toRect());
        };
        const auto count = [](const QImage& all, QColor wanted) {
            int found = 0;
            for (int y = 0; y < all.height(); ++y)
                for (int x = 0; x < all.width(); ++x) {
                    const QColor c = all.pixelColor(x, y);
                    found += std::abs(c.red() - wanted.red()) + std::abs(c.green() - wanted.green()) + std::abs(c.blue() - wanted.blue()) < 60;
                }
            return found;
        };
        // Markers: keys, names, snapping and saving.
        {
            timeline->forceActiveFocus();
            for (const int frame : {100, 20, 50}) {
                timeline->goTo(frame);
                QTest::keyClick(window, Qt::Key_M);
            }
            QTest::keyClick(window, Qt::Key_M); // the last one goes again
            const auto& markers = [&]() -> const auto& { return editor.sequence()->markers; };
            CHECK(editor.saved() && markers().size() == 2 && markers().contains(20) && markers().contains(100));
            const auto jump = [&](Qt::Key key) {
                QTest::keyClick(window, key, Qt::ControlModifier);
                return timeline->playhead();
            };
            CHECK(jump(Qt::Key_Left) == 20 && jump(Qt::Key_Left) == 20 && jump(Qt::Key_Right) == 100 && jump(Qt::Key_Right) == 100 && jump(Qt::Key_Left) == 20);
            timeline->goTo(0);
            auto* flag = named(window->contentItem(), QStringLiteral("marker1"));
            auto* title = named(window->contentItem(), QStringLiteral("markerName"));
            CHECK(flag && title && !title->isVisible());
            const QPoint middle = flag->mapToScene({4, 8}).toPoint();
            QTest::mouseClick(window, Qt::LeftButton, {}, middle);
            CHECK(timeline->playhead() == 100);
            QTest::mouseDClick(window, Qt::LeftButton, {}, middle);
            CHECK(title->isVisible() && title->hasActiveFocus());
            for (const char key : {'m', ' ', 's'}) QTest::keyClick(window, key);
            QTest::keyClick(window, Qt::Key_Return);
            CHECK(!title->isVisible() && markers().at(100) == "m s" && markers().size() == 2 && timeline->hasActiveFocus() && !player->playing());
            save("window-markers.png");
            { // A marker with a name is a chapter, but not after the end of the edit. "Copy" is not
              // clicked, because it would change the clipboard of whoever runs this.
                auto* dialog = window->findChild<QObject*>(QStringLiteral("chapters"));
                auto* written = window->findChild<QObject*>(QStringLiteral("chapterText"));
                auto* hint = window->findChild<QObject*>(QStringLiteral("chapterHint"));
                CHECK(dialog && written && hint);
                timeline->nameMarker(20, QStringLiteral("m <b>"));
                CHECK(QMetaObject::invokeMethod(dialog, "open"));
                QTest::qWait(300);
                CHECK(written->property("text").toString() == QStringLiteral("0:00 m <b>\n"));
                CHECK(hint->property("text").toString().contains(QStringLiteral("at least three")));
                save("window-chapters.png");
                CHECK(QMetaObject::invokeMethod(dialog, "close"));
                timeline->nameMarker(20, {});
                QTest::qWait(300);
                timeline->forceActiveFocus();
            }
            QTest::mousePress(window, Qt::LeftButton, {}, at(30, 0));
            QTest::mouseMove(window, at(50, 0));
            timeline->goTo(0); // only the marker holds
            QTest::mouseMove(window, at(68, 0));
            CHECK(timeline->snapped() == 100);
            QTest::mouseRelease(window, Qt::LeftButton, {}, at(68, 0));
            CHECK(clips(editor, 0)[0].frames == (Range{40, 100}) && editor.undo() && markers().size() == 2);
            CHECK(editor.openProject(folder) && timeline->markers().isEmpty() && editor.openProject(url("titles")) && markers().at(100) == "m s" && timeline->markers().size() == 2);
            for (const int frame : {20, 100}) {
                timeline->goTo(frame);
                timeline->toggleMarker();
            }
            CHECK(markers().empty() && goTo(10) == 10);
        }
        auto* button = named(window->contentItem(), QStringLiteral("addText"));
        auto* words = named(window->contentItem(), QStringLiteral("content"));
        auto* letters = named(window->contentItem(), QStringLiteral("letters"));
        CHECK(button && words && letters && !words->isVisible());
        QTest::mouseClick(window, Qt::LeftButton, {}, button->mapToScene({button->width() / 2, button->height() / 2}).toPoint());
        CHECK(editor.sequence()->tracks.size() == 2 && clips(editor, 1)[0].frames == (Range{10, 159}) && words->isVisible() && words->hasActiveFocus());
        // The keys of the edit are letters here. Typing replaces the first words.
        for (const char key : {'s', 'i', ' ', 'o'}) QTest::keyClick(window, key);
        CHECK(words->property("text") == QStringLiteral("si o") && !player->playing());
        wait([&] { return clips(editor, 1)[0].text.content == "si o"; });
        CHECK(clips(editor, 0).size() == 1 && timeline->markIn() < 0 && editor.saved());
        timeline->setText(QStringLiteral("color"), QStringLiteral("#ff00ff"));
        timeline->setText(QStringLiteral("size"), 30);
        CHECK(letters->property("value") == 300 && words->property("text") == QStringLiteral("si o"));
        onScreen();
        const int thin = count(part(save("window-text.png")), QColor(255, 0, 255));
        CHECK(thin > 100);
        timeline->setText(QStringLiteral("size"), 60);
        onScreen();
        CHECK(count(part(window->grabWindow()), QColor(255, 0, 255)) > 2 * thin);
        CHECK(goTo(9) == 9 && count(part(window->grabWindow()), QColor(255, 0, 255)) == 0); // before the text
        goTo(10);
        const auto grays = [&] { // between the two words, and in the corner
            onScreen();
            const QImage now = part(save("window-box.png"));
            return std::pair{now.pixelColor(now.width() * 51 / 100, now.height() / 2).lightness(), now.pixelColor(now.width() / 50, now.height() / 30).lightness()};
        };
        const auto bare = grays();
        timeline->setText(QStringLiteral("box"), true);
        const auto boxed = grays();
        CHECK(bare.first > 120 && boxed.first < 90 && boxed.first > 40 && bare.second == boxed.second);
        // Words that are not stored yet belong to their clip, also after another one is selected.
        words->forceActiveFocus();
        QTest::keyClick(window, 'x');
        QTest::mouseClick(window, Qt::LeftButton, {}, at(5, 0));
        CHECK(!words->isVisible() && clips(editor, 1)[0].text.content.find('x') != std::string::npos && clips(editor, 0)[0].text == Text{});
        QTest::mouseClick(window, Qt::LeftButton, {}, at(15, 1));
        CHECK(words->isVisible() && words->property("text").toString().toStdString() == clips(editor, 1)[0].text.content);
        // The same without a change of focus.
        words->forceActiveFocus();
        QTest::keyClick(window, 'y');
        const QString typed = words->property("text").toString();
        timeline->addText();
        CHECK(clips(editor, 2).size() == 1 && clips(editor, 2)[0].text.content != typed.toStdString());
        CHECK(clips(editor, 1)[0].text.content == typed.toStdString() && words->property("text").toString().toStdString() == clips(editor, 2)[0].text.content);
        timeline->removeSelected(false);
        QTest::mouseClick(window, Qt::LeftButton, {}, at(15, 1));
        CHECK(words->isVisible());
        // Without words, the last ones come back.
        words->forceActiveFocus();
        CHECK(QMetaObject::invokeMethod(words, "clear"));
        QTest::qWait(400);
        CHECK(!clips(editor, 1)[0].text.content.empty() && words->property("text") == QString());
        timeline->forceActiveFocus();
        CHECK(words->property("text").toString().toStdString() == clips(editor, 1)[0].text.content);
        // The file and an opened copy have the same text.
        const auto stored = digest(*editor.sequence());
        CHECK(editor.openProject(folder) && editor.openProject(url("titles")) && digest(*editor.sequence()) == stored);
        goTo(10);
        auto* exporter = window->findChild<Exporter*>();
        CHECK(exporter && exporter->start(url("text.mkv"), 0, 1, 8, 12));
        wait([&] { return !exporter->running(); });
        CHECK(exporter->succeeded());
        const QImage seen = part(window->grabWindow());
        const QSize frameSize = window->size();
        const double viewHeight = preview->height();
        CHECK(place.mkdir(QStringLiteral("text-seen")) && editor.createProject(url("text-seen")) && editor.importMedia({url("text.mkv")}));
        wait([&] { return !editor.importing(); });
        CHECK(goTo(1) == 9);
        // Fewer tracks leave more room, and both pictures need the same size.
        QTest::qWait(50);
        window->resize(frameSize.width(), frameSize.height() - qRound(preview->height() - viewHeight));
        wait([&] { return preview->height() == viewHeight; });
        goTo(2);
        const QImage written = part(window->grabWindow());
        window->resize(frameSize);
        CHECK(written.size() == seen.size() && std::abs(count(written, QColor(255, 0, 255)) - count(seen, QColor(255, 0, 255))) * 20 < count(seen, QColor(255, 0, 255)));
        // A cover over the white blocks 1 and 3 of picture 10.
        {
            CHECK(place.mkdir(QStringLiteral("hidden")) && ProjectStore::create(files, file("hidden"), base));
            CHECK(editor.openProject(url("hidden")) && goTo(10) == 10);
            auto* add = named(window->contentItem(), QStringLiteral("addCover"));
            CHECK(add);
            QTest::mouseClick(window, Qt::LeftButton, {}, add->mapToScene({add->width() / 2, add->height() / 2}).toPoint());
            CHECK(editor.sequence()->tracks.size() == 2 && clips(editor, 1)[0].frames == (Range{10, 159}) && editor.saved());
            const auto field = [&](const char* name) { return named(window->contentItem(), QLatin1String(name)); };
            CHECK(field("width")->isVisible() && field("width")->property("value") == 300 && field("height")->property("value") == 200 && field("blur")->property("value") == 50);
            CHECK(!field("scale")->isVisible() && !field("left")->isVisible() && !field("speed")->isVisible() && !field("content")->isVisible());
            CHECK(onScreen() == 10); // between the blocks
            auto* outline = field("outline");
            const QRectF canvas = preview->canvas();
            const double unit = canvas.width() / fixtureWidth;
            const auto edges = [&] { return QRectF(outline->position(), outline->size()); };
            const auto pull = [&](QPointF grip, QPointF by) {
                const QPoint begin = preview->mapToScene(grip).toPoint();
                QTest::mousePress(window, Qt::LeftButton, {}, begin);
                QTest::mouseMove(window, begin + (by / 2).toPoint());
                QTest::mouseMove(window, begin + by.toPoint());
                QTest::mouseRelease(window, Qt::LeftButton, {}, begin + by.toPoint());
                wait([&] { return preview->settled(); });
            };
            CHECK(outline->isVisible() && std::abs(edges().width() - .3 * canvas.width()) < 1 && std::abs(edges().height() - .2 * canvas.height()) < 1);
            pull(edges().center(), QPointF(-48, -40) * unit);
            timeline->setCover(QStringLiteral("blur"), 50);
            const int even = onScreen();
            save("window-cover.png");
            CHECK(even == 14); // the black block 2 between them has the same light as they have
            CHECK(QMetaObject::invokeMethod(field("solid"), "click") && clips(editor, 1)[0].cover.blur == Rational{0} && onScreen() == 0);
            CHECK(!field("blur")->isVisible() && field("solid")->property("checked").toBool());
            CHECK(goTo(9) == 9 && !outline->isVisible() && goTo(10) == 0 && outline->isVisible());
            // A corner moves alone, in one edit.
            const QRectF smaller = edges();
            const auto placed = digest(*editor.sequence());
            pull(smaller.bottomRight() - QPointF(1, 1), QPointF(40, 12));
            const QRectF grown = edges();
            CHECK(std::abs(grown.left() - smaller.left()) < 1 && std::abs(grown.top() - smaller.top()) < 1);
            CHECK(std::abs(grown.width() - smaller.width() - 40) < 1.5 && std::abs(grown.height() - smaller.height() - 12) < 1.5);
            pull(grown.topLeft() + QPointF(1, 1), QPointF(500, 500)); // it cannot turn over
            CHECK(edges().width() > 4 && edges().width() < 12 && std::abs(edges().right() - grown.right()) < 1.5);
            CHECK(editor.undo() && editor.undo() && digest(*editor.sequence()) == placed && onScreen() == 0);
            // The export hides the same.
            CHECK(exporter->start(url("hidden.mkv"), 0, 1, 8, 12));
            wait([&] { return !exporter->running(); });
            CHECK(exporter->succeeded() && place.mkdir(QStringLiteral("hidden-seen")) && editor.createProject(url("hidden-seen")) && editor.importMedia({url("hidden.mkv")}));
            wait([&] { return !editor.importing(); });
            CHECK(goTo(1) == 9 && goTo(2) == 0);
        }
        // A cover that moves over time.
        {
            CHECK(place.mkdir(QStringLiteral("moving")) && ProjectStore::create(files, file("moving"), base));
            CHECK(editor.openProject(url("moving")) && goTo(10) == 10);
            timeline->addCover();
            const auto field = [&](const char* name) { return named(window->contentItem(), QLatin1String(name)); };
            const auto cover = [&]() -> Clip { return clips(editor, 1)[0]; };
            timeline->setCover(QStringLiteral("blur"), 0);
            timeline->setCover(QStringLiteral("width"), 100); // over all blocks
            const double unit = preview->canvas().width() / fixtureWidth;
            auto* outline = field("outline");
            const auto centre = [&] { return outline->position().y() + outline->height() / 2; };
            const auto pull = [&](QPointF by) {
                const QPoint begin = outline->mapToScene({outline->width() / 2, outline->height() / 2}).toPoint();
                QTest::mousePress(window, Qt::LeftButton, {}, begin);
                QTest::mouseMove(window, begin + (by / 2).toPoint());
                QTest::mouseMove(window, begin + by.toPoint());
                QTest::mouseRelease(window, Qt::LeftButton, {}, begin + by.toPoint());
                wait([&] { return preview->settled(); });
            };
            CHECK(onScreen() == 10 && outline->isVisible()); // the outline needs the finished picture
            pull(QPointF(0, -40) * unit);
            CHECK(onScreen() == 0);
            auto* moving = field("moving");
            tab("image");
            CHECK(moving && moving->isVisible() && moving->isEnabled() && !moving->property("checked").toBool() && !field("removePoint")->isVisible());
            CHECK(QMetaObject::invokeMethod(moving, "click") && moving->property("checked").toBool() && cover().path.size() == 1 && onScreen() == 0);
            const double begun = centre();
            CHECK(goTo(40) == 0 && !field("removePoint")->isEnabled());
            pull(QPointF(0, 70) * unit);
            CHECK(cover().path.size() == 2 && onScreen() == 40 && field("removePoint")->isEnabled());
            const double ended = centre();
            CHECK(ended - begun > 65 * unit && goTo(10) == 0 && std::abs(centre() - begun) < 1);
            goTo(25);
            CHECK(std::abs(centre() - (begun + ended) / 2) < 1 && std::abs(field("y")->property("value").toInt() - timeline->placement()[QStringLiteral("y")].toDouble() * 10) <= .5);
            // Both points are drawn on the clip, also the one at its start.
            const QImage marked = save("window-moving.png");
            for (const std::int64_t f : {10, 40}) {
                const QPointF spot = timeline->mapToScene(timeline->position(f, 1)) + QPointF(0, 11);
                bool found = false;
                for (int x = -2; x <= 4; ++x) found = found || marked.pixelColor(((spot + QPointF(x, 0)) * marked.devicePixelRatio()).toPoint()) == QColor(0xf1, 0xf4, 0xf7);
                CHECK(found);
            }
            // It uncovers the numbers on its way.
            std::vector<int> shown;
            outline->setOpacity(0); // its line crosses the places where the number is read
            for (int f = 10; f < 45; ++f) shown.push_back(goTo(f));
            outline->setOpacity(1);
            CHECK(std::ranges::count(shown, -1) == 0);
            CHECK(std::ranges::is_partitioned(shown, [](int number) { return number == 0; }) && std::ranges::count(shown, 0) > 5 && std::ranges::count(shown, 0) < 28);
            // Gently, it covers less of the way at first and gets to the same places.
            goTo(17);
            const double evenly = centre();
            auto* smooth = field("smooth");
            CHECK(smooth && smooth->isVisible() && !smooth->property("checked").toBool() && QMetaObject::invokeMethod(smooth, "click"));
            CHECK(smooth->property("checked").toBool() && cover().smooth && editor.message().isEmpty());
            goTo(17);
            CHECK(centre() < evenly - 2 && centre() > begun);
            goTo(25);
            CHECK(std::abs(centre() - (begun + ended) / 2) < 1);
            goTo(40);
            CHECK(std::abs(centre() - ended) < 1 && QMetaObject::invokeMethod(smooth, "click") && !cover().smooth && !smooth->property("checked").toBool());
            // The points are reached with the buttons, and a field makes a new one.
            const auto press = [&](const char* name) { CHECK(QMetaObject::invokeMethod(field(name), "click")); };
            goTo(25);
            press("pointAfter");
            CHECK(timeline->playhead() == 40);
            press("pointBefore");
            CHECK(timeline->playhead() == 10);
            press("pointBefore");
            CHECK(timeline->playhead() == 10);
            goTo(25);
            timeline->setCover(QStringLiteral("height"), 90);
            CHECK(cover().path.size() == 3 && timeline->cover()[QStringLiteral("height")] == 90. && cover().cover.height == Rational(1, 5));
            timeline->setLevel(QStringLiteral("fadeOut"), 1); // another field keeps the path
            CHECK(cover().path.size() == 3 && editor.undo());
            timeline->setCover(QStringLiteral("blur"), 7); // the strength is the same everywhere
            CHECK(cover().path.size() == 3 && cover().cover.blur == Rational(7, 100) && cover().cover.height == Rational(1, 5) && editor.undo());
            press("removePoint");
            CHECK(cover().path.size() == 2 && goTo(24) == shown[14]);
            { // The same moment at another place when its point is dragged, also backwards.
                const auto points = [&] { std::vector<std::int64_t> all; for (const Pose& pose : cover().path) all.push_back(frameOf(*editor.sequence(), cover(), pose.at)); return all; };
                const Clip still = cover();
                const auto drag = [&](std::int64_t grab, std::int64_t end) {
                    const QPoint low(0, 13), a = at(grab, 1) + low, b = at(end, 1) + low;
                    QTest::mousePress(window, Qt::LeftButton, {}, a);
                    for (int i = 1; i <= 10; ++i) QTest::mouseMove(window, a + (b - a) * i / 10);
                    QTest::mouseRelease(window, Qt::LeftButton, {}, b);
                };
                CHECK(points() == (std::vector<std::int64_t>{10, 40}));
                drag(40, 30);
                CHECK(points() == (std::vector<std::int64_t>{10, 30}) && cover().path[1].placement == still.path[1].placement && cover().frames == still.frames && editor.undo());
                CHECK(cover() == still);
            }
            // Away from the clip, nothing changes.
            goTo(5);
            const auto unmoved = digest(*editor.sequence());
            timeline->place(QStringLiteral("x"), 3);
            CHECK(!moving->isEnabled() && digest(*editor.sequence()) == unmoved && editor.message().contains(QStringLiteral("playhead")));
            // The export moves it the same way.
            CHECK(exporter->start(url("moving.mkv"), 0, 1, 10, 45));
            wait([&] { return !exporter->running(); });
            CHECK(exporter->succeeded());
            // A picture that grows, around its centre.
            {
                CHECK(editor.setState(editor.sequence()->tracks[1]->id, {.muted = true}));
                Placement tripled;
                tripled.scale = Rational{3};
                const Clip lower = clips(editor, 0)[0];
                Clip growing = lower;
                growing.path = withPose(*editor.sequence(), lower, 10, {}, {});
                CHECK(editor.apply(PlaceClip{lower.id, {}, {}, withPose(*editor.sequence(), growing, 40, tripled, {})}));
                QTest::mouseClick(window, Qt::LeftButton, {}, at(12, 0));
                CHECK(timeline->selected() == lower.id && goTo(10) == 10);
                const double narrow = outline->width();
                goTo(25);
                CHECK(std::abs(outline->width() - 2 * narrow) < 1 && timeline->placement()[QStringLiteral("scale")] == 200.);
                save("window-growing.png");
                CHECK(editor.undo() && goTo(25) == 25 && editor.setState(editor.sequence()->tracks[1]->id, {}));
                QTest::mouseClick(window, Qt::LeftButton, {}, at(12, 1));
                CHECK(timeline->selected() == cover().id);
            }
            // Without the movement, the look at the playhead stays.
            goTo(40);
            press("moving");
            CHECK(cover().path.empty() && onScreen() == 40 && goTo(10) == 10 && std::abs(centre() - ended) < 1 && editor.undo());
            CHECK(place.mkdir(QStringLiteral("moving-seen")) && editor.createProject(url("moving-seen")) && editor.importMedia({url("moving.mkv")}));
            wait([&] { return !editor.importing(); });
            for (int f = 0; f < 35; ++f) CHECK(goTo(f) == shown[static_cast<std::size_t>(f)]);
        }
        // A wide picture on a high canvas: whole, or without a gap. Its edge is gray, and the canvas is black.
        {
            Sequence high = empty;
            high.width = 160;
            high.height = 320;
            Session upright = *Session::restore(high, 1, 1);
            const AssetId wide = *upright.addAsset({Rational{0}, Rational(90 * 1001, 30000), file("picture.mkv").generic_string(), 0});
            CHECK(upright.apply(upright.revision(), std::vector<InsertClip>{{upright.addTrack(TrackKind::Video), {{}, {}, wide, {0, 60}, Rational{0}, Rational{1}, false}}}));
            CHECK(place.mkdir(QStringLiteral("upright")));
            CHECK(ProjectStore::create(files, file("upright"), upright));
            CHECK(editor.openProject(url("upright")));
            timeline->goTo(0);
            wait([&] { return preview->settled(); });
            QTest::mouseClick(window, Qt::LeftButton, {}, at(5, 0));
            // Whether the picture reaches the left, right, top and bottom edge of the canvas.
            const auto reaches = [&] {
                wait([&] { return preview->settled(); });
                const QImage grabbed = window->grabWindow();
                const QRectF canvas = preview->mapRectToScene(preview->canvas()).adjusted(1, 1, -2, -2);
                std::string edgesHit;
                for (const QPointF& spot : {QPointF(canvas.left(), canvas.center().y()), QPointF(canvas.right(), canvas.center().y()),
                                            QPointF(canvas.center().x(), canvas.top()), QPointF(canvas.center().x(), canvas.bottom())})
                    edgesHit += grabbed.pixelColor((spot * grabbed.devicePixelRatio()).toPoint()).lightness() > 60 ? '1' : '0';
                return edgesHit;
            };
            const auto press = [&](const char* name) {
                auto* tool = named(window->contentItem(), QLatin1String(name));
                CHECK(tool && tool->isVisible() && tool->isEnabled() && QMetaObject::invokeMethod(tool, "click"));
                return clips(editor, 0)[0].placement;
            };
            CHECK(reaches() == "1100");
            const Placement filled = press("fill");
            const double needed = 2. * fixtureWidth / fixtureHeight, got = static_cast<double>(filled.scale.num()) / static_cast<double>(filled.scale.den());
            CHECK(filled.x == Rational{0} && filled.y == Rational{0} && got >= needed && got < needed * 1.002);
            CHECK(editor.undo() && !editor.canUndo() && press("fit") == Placement{} && !editor.canUndo()); // it already fits
            // With a crop on one side, the rest is centred.
            timeline->place(QStringLiteral("left"), 50);
            CHECK(reaches() == "0100");
            const Placement fitted = press("fit");
            CHECK(fitted.scale > Rational(199, 100) && fitted.scale <= Rational{2} && std::abs(static_cast<double>(fitted.x.num()) / static_cast<double>(fitted.x.den()) + .5) < .002);
            CHECK(reaches() == "1100");
            const Placement all = press("fill");
            CHECK(all.left == Rational(1, 2) && all.scale > fitted.scale && all.y == Rational{0});
            save("window-fill.png");
            // The export has no gap at the top and the bottom either. The sides go beyond the canvas.
            CHECK(LongWork::count() == 0 && exporter->start(url("filled.mkv"), 0, 1, 0, 2) && LongWork::count() == 1);
            wait([&] { return !exporter->running(); });
            auto result = std::move(VideoReader::open(file("filled.mkv"), 0)).value();
            const auto covered = toImage(*result.read(0), result.info(), 160, 320);
            CHECK(covered && covered->width == 160 && covered->height == 320);
            for (int x = 0; x < 160; ++x)
                for (const int y : {0, 319}) CHECK((covered->pixels[static_cast<std::size_t>(y * 160 + x)] & 255) > 60);
            { // Other colors for every part of the recording, on screen and in the export.
                CHECK(editor.apply(SplitClip{clips(editor, 0)[0].id, 30}));
                timeline->goTo(0);
                { // Another shape of the picture, and one place for both parts.
                    auto* shape = window->findChild<QQuickItem*>(QStringLiteral("shape"));
                    CHECK(shape && shape->isVisible() && editor.shapes().size() == 5 && editor.shapes()[4].contains(QStringLiteral("160 x 320")));
                    CHECK(shape->property("count") == 5 && shape->property("currentIndex") == 4 && editor.shape() == 4 && !editor.setShape(4) && !editor.setShape(5) && !editor.setShape(-1));
                    CHECK(editor.setShape(0) && editor.sequence()->width == 284 && editor.sequence()->height == 160 && shape->property("currentIndex") == 0);
                    CHECK(editor.setShape(2) && editor.sequence()->width == 160 && editor.sequence()->height == 160 && shape->property("currentIndex") == 2 && shape->property("count") == 5);
                    CHECK(editor.saved());
                    wait([&] { return preview->settled() && preview->canvas().width() == preview->canvas().height(); });
                    const Placement square = press("fill");
                    CHECK(clips(editor, 0)[1].placement != square);
                    press("placeParts");
                    CHECK(clips(editor, 0)[1].placement == square && editor.message().contains(QStringLiteral("1 part")));
                    press("placeParts");
                    CHECK(editor.message().contains(QStringLiteral("already")));
                    wait([&] { return preview->settled(); });
                    save("window-shape.png");
                    CHECK(exporter->start(url("square.mkv"), 0, 1, 0, 2));
                    wait([&] { return !exporter->running(); });
                    auto squared = std::move(VideoReader::open(file("square.mkv"), 0)).value();
                    CHECK(squared.info().width == 160 && squared.info().height == 160);
                    CHECK(editor.undo() && editor.undo() && editor.sequence()->width == 160 && editor.sequence()->height == 160); // the shape is no edit of clips
                    CHECK(editor.setShape(4) && editor.sequence()->height == 320 && shape->property("currentIndex") == 4);
                }
                const auto middle = [&] {
                    wait([&] { return preview->settled(); });
                    const QImage grabbed = window->grabWindow();
                    return grabbed.pixelColor((preview->mapRectToScene(preview->canvas()).center() * grabbed.devicePixelRatio()).toPoint());
                };
                { // The histogram, shown with its key.
                    QImage known(100, 10, QImage::Format_RGB32);
                    known.fill(qRgb(2, 0, 1));
                    for (int y = 0; y < 10; ++y)
                        for (int x = 0; x < 40; ++x) known.setPixel(x, y, x < 10 ? qRgb(255, 253, 254) : x < 20 ? qRgb(3, 2, 0) : qRgb(10, 20, 252));
                    const Distribution counted = distribution(known);
                    CHECK(counted.black == 60 && counted.white == 10 && counted.counts[0][2] == 600 && counted.counts[1][20] == 200 && counted.counts[2][252] == 200 && counted.counts[2][254] == 100);
                    CHECK(distribution(QImage()).black == 0);
                    { // The other two views. The left half is black, the right one is a strong red.
                        QImage halves(512, 64, QImage::Format_RGB32);
                        halves.fill(qRgb(200, 0, 0));
                        for (int y = 0; y < 64; ++y) std::fill_n(reinterpret_cast<QRgb*>(halves.scanLine(y)), 256, qRgb(0, 0, 0));
                        const QImage waves = waveform(halves, {256, 256}), colors = vectorscope(halves, 256);
                        CHECK(waves.size() == QSize(256, 256) && colors.size() == QSize(256, 256) && waveform(QImage(), {9, 9}).isNull() && vectorscope(QImage(), 9).isNull() && waveform(halves, {}).isNull());
                        const auto lit = [](const QImage& square) {
                            std::set<std::pair<int, int>> points;
                            for (int y = 0; y < 256; ++y)
                                for (int x = 0; x < 256; ++x)
                                    if (qAlpha(square.pixel(x, y))) points.emplace(x, y);
                            return points;
                        };
                        std::set<std::pair<int, int>> wavesWanted;
                        for (int x = 0; x < 256; ++x) wavesWanted.emplace(x, x < 128 ? 255 : 255 - 43); // 200 * .2126
                        CHECK(lit(waves) == wavesWanted);
                        const QImage low = waveform(halves, {8, 52}); // 5 values for each row
                        for (int y = 0; y < 52; ++y)
                            for (int x = 0; x < 8; ++x) CHECK((qAlpha(low.pixel(x, y)) > 0) == (y == (x < 4 ? 51 : 42)));
                        const QPointF red = hue(qRgb(200, 0, 0));
                        CHECK(std::abs(red.x() - (128 - 42.52 / 1.8556)) < .01 && std::abs(red.y() - 28) < .01); // its place in BT.709
                        CHECK(lit(colors) == (std::set<std::pair<int, int>>{{128, 128}, {static_cast<int>(red.x()), static_cast<int>(red.y())}}));
                        CHECK(qRed(colors.pixel(static_cast<int>(red.x()), static_cast<int>(red.y()))) > 200 && qGreen(colors.pixel(static_cast<int>(red.x()), static_cast<int>(red.y()))) < 80);
                    }
                    QImage large(3840, 2160, QImage::Format_RGB32); // a third of it is white
                    large.fill(Qt::white);
                    for (int y = 0; y < 1440; ++y) std::fill_n(reinterpret_cast<QRgb*>(large.scanLine(y)), 3840, qRgb(0, 0, 0));
                    const auto begun = std::chrono::steady_clock::now();
                    const Distribution third = distribution(large);
                    std::fprintf(stderr, "histogram of a 4K picture: %.2f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begun).count());
                    CHECK(std::abs(third.white - 100 / 3.) < .5 && std::abs(third.black - 200 / 3.) < .5);
                    const auto drawnFrom = std::chrono::steady_clock::now();
                    CHECK(!waveform(large, {516, 160}).isNull() && !vectorscope(large, 516).isNull());
                    std::fprintf(stderr, "waveform and vectorscope of it: %.2f ms\n", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - drawnFrom).count());

                    auto* scope = window->findChild<QQuickItem*>(QStringLiteral("scope"));
                    auto* drawing = window->findChild<Histogram*>(QStringLiteral("histogram"));
                    CHECK(scope && drawing && !scope->isVisible());
                    timeline->forceActiveFocus();
                    QTest::keyClick(window, Qt::Key_V);
                    CHECK(scope->isVisible());
                    const auto center = [&] { // of what is drawn, from 0 at the left to 1
                        wait([&] { return preview->settled(); });
                        const QImage entire = save("window-histogram.png");
                        const QRectF area = drawing->mapRectToScene(drawing->boundingRect());
                        const QImage drawn = entire.copy(QRectF(area.topLeft() * entire.devicePixelRatio(), area.size() * entire.devicePixelRatio()).toRect());
                        double sum = 0, weight = 0;
                        for (int y = 0; y < drawn.height(); ++y)
                            for (int x = 0; x < drawn.width(); ++x)
                                if (qGreen(drawn.pixel(x, y)) > 100) {
                                    sum += x;
                                    ++weight;
                                }
                        CHECK(weight > 0);
                        return sum / weight / drawn.width();
                    };
                    const double dark = center();
                    CHECK(drawing->black() == distribution(preview->image()).black && drawing->white() == distribution(preview->image()).white);
                    timeline->setGrade(QStringLiteral("brightness"), 50);
                    const double light = center();
                    std::fprintf(stderr, "histogram: middle at %.2f, brighter at %.2f\n", dark, light);
                    CHECK(light > dark + .02);
                    timeline->setGrade(QStringLiteral("brightness"), 100);
                    CHECK(editor.undo() && editor.undo());
                    for (const int view : {1, 2}) {
                        auto* choice = window->findChild<QQuickItem*>(view == 1 ? QStringLiteral("view1") : QStringLiteral("view2"));
                        CHECK(choice && choice->isVisible());
                        QTest::mouseClick(window, Qt::LeftButton, {}, choice->mapToScene({choice->width() / 2, choice->height() / 2}).toPoint());
                        QTest::qWait(30);
                        CHECK(drawing->view() == view && window->findChild<QQuickItem*>(QStringLiteral("blacks"))->isVisible() == (view == 1));
                        center();
                        save(view == 1 ? "window-scope-waveform.png" : "window-scope-colors.png");
                    }
                    drawing->setView(3);
                    CHECK(drawing->view() == 2);
                    drawing->setView(0);
                    timeline->forceActiveFocus();
                    QTest::keyClick(window, Qt::Key_V);
                    CHECK(!scope->isVisible());
                    wait([&] { return preview->settled(); });
                }
                const QColor plain = middle();
                timeline->setGrade(QStringLiteral("brightness"), 50);
                timeline->setGrade(QStringLiteral("warmth"), 100);
                CHECK(clips(editor, 0).size() == 2 && std::ranges::all_of(clips(editor, 0), [](const Clip& c) { return c.grade == Grade{Rational(1, 2), {}, {}, Rational{1}}; }));
                auto* bright = named(window->contentItem(), QStringLiteral("brightness"));
                tab("color");
                CHECK(bright && bright->isVisible() && bright->property("value") == 500);
                const QColor warm = middle();
                CHECK(warm.green() > plain.green() + 5 && warm.red() > warm.green() + 5 && warm.blue() < warm.green() - 5);
                save("window-grade.png");
                timeline->setGrade(QStringLiteral("highlights"), -100);
                CHECK(clips(editor, 0)[1].grade.highlights == Rational{-1} && named(window->contentItem(), QStringLiteral("highlights"))->property("value") == -1000);
                CHECK(middle().red() < warm.red() && editor.undo() && middle() == warm);
                timeline->setGrade(QStringLiteral("brightness"), 101);
                CHECK(clips(editor, 0)[0].grade.brightness == Rational(1, 2));
                CHECK(exporter->start(url("graded.mkv"), 0, 1, 0, 2));
                wait([&] { return !exporter->running(); });
                auto again = std::move(VideoReader::open(file("graded.mkv"), 0)).value();
                const auto delivered = toImage(*again.read(0), again.info(), 160, 320);
                const Image wanted = graded(*covered, clips(editor, 0)[0].grade);
                CHECK(delivered && delivered->pixels.size() == wanted.pixels.size());
                for (int shift = 0; shift < 24; shift += 8) {
                    double off = 0;
                    for (std::size_t i = 0; i < wanted.pixels.size(); ++i) off += std::abs(static_cast<double>(delivered->pixels[i] >> shift & 255) - static_cast<double>(wanted.pixels[i] >> shift & 255));
                    CHECK(off / static_cast<double>(wanted.pixels.size()) < 2);
                }
                CHECK(editor.undo() && editor.undo() && editor.undo() && middle() == plain);
                { // A blue screen above that picture lets it through.
                    timeline->setGrade(QStringLiteral("warmth"), -100);
                    timeline->setGrade(QStringLiteral("saturation"), 100);
                    CHECK(exporter->start(url("blue.mkv"), 0, 1, 0, 2));
                    wait([&] { return !exporter->running(); });
                    CHECK(exporter->succeeded());
                    Session screen = *Session::restore(high, 1, 1);
                    const TrackId below = screen.addTrack(TrackKind::Video), above = screen.addTrack(TrackKind::Video);
                    const AssetId game = *screen.addAsset({Rational{0}, Rational(2, 25), file("graded.mkv").generic_string(), 0});
                    const AssetId camera = *screen.addAsset({Rational{0}, Rational(2, 25), file("blue.mkv").generic_string(), 0});
                    CHECK(screen.apply(screen.revision(), std::vector<InsertClip>{{below, {{}, {}, game, {0, 2}, Rational{0}, Rational{1}, false}},
                                                                                 {above, {{}, {}, camera, {0, 2}, Rational{0}, Rational{1}, false}}}));
                    CHECK(place.mkdir(QStringLiteral("blue-screen")));
                    CHECK(ProjectStore::create(files, file("blue-screen"), screen));
                    CHECK(editor.openProject(url("blue-screen")));
                    timeline->goTo(0);
                    const QColor hidden = middle();
                    CHECK(hidden.blue() > hidden.red() + 30);
                    QTest::mouseClick(window, Qt::LeftButton, {}, at(1, 1));
                    timeline->goTo(0);
                    timeline->setGrade(QStringLiteral("noBlue"), 100);
                    CHECK(clips(editor, 1)[0].grade.noBlue == Rational{1} && clips(editor, 0)[0].grade == Grade{});
                    const QColor through = middle();
                    save("window-screen.png");
                    CHECK(std::abs(through.red() - warm.red()) < 6 && std::abs(through.green() - warm.green()) < 6 && std::abs(through.blue() - warm.blue()) < 6);
                    CHECK(exporter->start(url("through.mkv"), 0, 1, 0, 2));
                    wait([&] { return !exporter->running(); });
                    auto keyed = std::move(VideoReader::open(file("through.mkv"), 0)).value();
                    const auto out = toImage(*keyed.read(0), keyed.info(), 160, 320);
                    CHECK(out && std::abs(static_cast<int>(out->pixels[160 * 160 + 80] >> 16 & 255) - warm.red()) < 8 && std::abs(static_cast<int>(out->pixels[160 * 160 + 80] & 255) - warm.blue()) < 8);
                    // Without the key, the same picture brightens what is below it.
                    timeline->setGrade(QStringLiteral("noBlue"), 0);
                    CHECK(middle() == hidden);
                    { // A curve, with the mouse and the keyboard.
                        tab("color");
                        const QSize small = window->size();
                        window->resize(780, 900);
                        QTest::qWait(50);
                        auto* line = named(window->contentItem(), QStringLiteral("curve"));
                        CHECK(line && line->isVisible());
                        const auto on = [&](double x, double y) { return line->mapToScene({6 + x * (line->width() - 12), line->height() - 6 - y * (line->height() - 12)}).toPoint(); };
                        const auto curves = [&] { return clips(editor, 1)[0].grade.curves; };
                        const auto close = [](const CurvePoint& point, double x, double y) { return std::abs(curvePoint(point).x() - x) < .01 && std::abs(curvePoint(point).y() - y) < .01; };
                        const Grade straight = clips(editor, 1)[0].grade;
                        const std::size_t many = clips(editor, 1).size();
                        CHECK(curves()[0].empty());
                        QTest::mousePress(window, Qt::LeftButton, {}, on(.5, .5));
                        for (const double y : {.6, .7, .8}) {
                            QTest::mouseMove(window, on(.5, y));
                            QTest::qWait(60);
                        }
                        QTest::mouseMove(window, on(.4, .9)); // the last step comes with the release
                        QTest::mouseRelease(window, Qt::LeftButton, {}, on(.4, .9));
                        CHECK(curves()[0].size() == 3 && close(curves()[0][1], .4, .9) && line->property("chosen") == 1);
                        CHECK(middle().lightness() > hidden.lightness() + 20);
                        save("window-curve.png");
                        CHECK(editor.undo() && clips(editor, 1)[0].grade == straight && line->property("count") == 2 && editor.redo());
                        QTest::mouseClick(window, Qt::LeftButton, {}, on(.4, .9));
                        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
                        QTest::keyClick(window, Qt::Key_Right);
                        CHECK(close(curves()[0][1], .41, .8));
                        QTest::keyClick(window, Qt::Key_Insert); // between this one and the last
                        CHECK(curves()[0].size() == 4 && line->property("chosen") == 2);
                        for (const Qt::Key way : {Qt::Key_PageUp, Qt::Key_PageDown}) { // to an end, which cannot be removed
                            for (int i = 0; i < 5; ++i) QTest::keyClick(window, way);
                            QTest::keyClick(window, Qt::Key_Delete);
                            CHECK(curves()[0].size() == 4 && line->property("count") == 4 && line->property("chosen") == (way == Qt::Key_PageUp ? 0 : 3));
                        }
                        QTest::keyClick(window, Qt::Key_PageUp);
                        for (int i = 0; i < 12; ++i) QTest::keyClick(window, Qt::Key_Left, Qt::ShiftModifier); // stops at its neighbor
                        CHECK(std::abs(curvePoint(curves()[0][2]).x() - curvePoint(curves()[0][1]).x() - .01) < .0011);
                        for (int i = 0; i < 4; ++i) QTest::keyClick(window, Qt::Key_Delete); // the ends stay, and so does the clip
                        CHECK(curves()[0].empty() && line->property("count") == 2 && clips(editor, 1).size() == many);
                        auto* scope = window->findChild<QQuickItem*>(QStringLiteral("scope"));
                        QTest::keyClick(window, Qt::Key_V); // the other keys do what they do on the timeline
                        CHECK(scope->isVisible() && line->hasActiveFocus());
                        QTest::keyClick(window, Qt::Key_V);
                        CHECK(!scope->isVisible());
                        CHECK(QMetaObject::invokeMethod(named(window->contentItem(), QStringLiteral("curve1")), "click"));
                        QTest::mouseClick(window, Qt::LeftButton, {}, on(.25, .75));
                        CHECK(curves()[1].size() == 3 && close(curves()[1][1], .25, .75) && curves()[0].empty());
                        QTest::qWait(QGuiApplication::styleHints()->mouseDoubleClickInterval() + 50);
                        QTest::mouseDClick(window, Qt::LeftButton, {}, on(.25, .75));
                        CHECK(curves()[1].empty());
                        timeline->setCurve(3, {QPointF(0, 1), QPointF(1, 0)});
                        CHECK(line->property("count") == 2 && curves()[3].size() == 2);
                        CHECK(QMetaObject::invokeMethod(named(window->contentItem(), QStringLiteral("curve3")), "click"));
                        CHECK(line->property("points").toList()[0].toPointF() == QPointF(0, 1));
                        CHECK(QMetaObject::invokeMethod(named(window->contentItem(), QStringLiteral("resetCurve")), "click"));
                        CHECK(QMetaObject::invokeMethod(named(window->contentItem(), QStringLiteral("curve0")), "click"));
                        CHECK(clips(editor, 1)[0].grade == straight && middle() == hidden);
                        window->resize(small);
                        timeline->forceActiveFocus();
                    }
                    { // A look turns the colors around, in the preview and in a file. The project keeps a copy of it.
                        const auto put = [&](const char* name, const QByteArray& content) {
                            std::filesystem::create_directories(file("from"));
                            QFile cubeFile(file(name));
                            CHECK(cubeFile.open(QIODevice::WriteOnly) && cubeFile.write(content) == content.size());
                        };
                        put("from/Turned.cube", "LUT_1D_SIZE 2\n1 1 1\n0 0 0\n");
                        put("from/Broken.cube", "LUT_1D_SIZE 2\n1 1 1\n");
                        const std::size_t steps = editor.canUndo() ? 1 : 0;
                        const auto near = [](const QColor& a, const QColor& b, int most) { return std::abs(a.red() - b.red()) <= most && std::abs(a.green() - b.green()) <= most && std::abs(a.blue() - b.blue()) <= most; };
                        const QColor turned(255 - hidden.red(), 255 - hidden.green(), 255 - hidden.blue());
                        timeline->addLook(url("from/Broken.cube"));
                        CHECK(steps == 1 && editor.message().contains(QStringLiteral("Broken.cube")) && clips(editor, 1)[0].look == Look{} && !std::filesystem::exists(editor.looks()));
                        timeline->addLook(url("from/Turned.cube"));
                        CHECK(clips(editor, 1)[0].look == (Look{"Turned.cube", Rational{1}}) && clips(editor, 0)[0].look == Look{} && timeline->cube()[QStringLiteral("name")] == QStringLiteral("Turned.cube"));
                        CHECK(near(middle(), turned, 1));
                        CHECK(exporter->start(url("turned.mkv"), 0, 1, 0, 2));
                        wait([&] { return !exporter->running(); });
                        auto worn = std::move(VideoReader::open(file("turned.mkv"), 0)).value();
                        const auto shown = toImage(*worn.read(0), worn.info(), 160, 320);
                        CHECK(shown && near(QColor::fromRgb(shown->pixels[160 * 160 + 80]), turned, 8));
                        tab("color");
                        auto* chosenLook = named(window->contentItem(), QStringLiteral("chooseLook"));
                        auto* strength = named(window->contentItem(), QStringLiteral("strength"));
                        auto* removal = named(window->contentItem(), QStringLiteral("removeLook"));
                        CHECK(chosenLook && strength && removal && chosenLook->property("text") == QStringLiteral("Turned") && strength->isVisible() && strength->property("value") == 1000 && removal->isVisible());
                        const QSize small = window->size();
                        window->resize(780, 760); // shows all of the tab
                        save("window-look.png");
                        window->resize(small);
                        timeline->adjust(QStringLiteral("strength"), 20, true); // one drag of the slider is one edit
                        timeline->adjust(QStringLiteral("strength"), 50, false);
                        CHECK(editor.undo() && clips(editor, 1)[0].look.strength == Rational{1} && editor.redo() && strength->property("value") == 500);
                        CHECK(clips(editor, 1)[0].look.strength == Rational(1, 2) && near(middle(), QColor(127, 127, 127), 2));
                        // The same file again is the same copy, and another one with its name does not replace it.
                        timeline->addLook(url("from/Turned.cube"));
                        put("from/Turned.cube", "LUT_1D_SIZE 2\n0 0 0\n0 0 0\n");
                        CHECK(clips(editor, 1)[0].look == (Look{"Turned.cube", Rational{1}}));
                        timeline->addLook(url("from/Turned.cube"));
                        CHECK(clips(editor, 1)[0].look.file == "Turned 2.cube" && near(middle(), Qt::black, 0) && editor.undo() && near(middle(), turned, 1));
                        // Without its file, the picture is shown without it, and an export stops.
                        std::filesystem::rename(editor.looks() / "Turned.cube", file("from/away"));
                        CHECK(exporter->start(url("away.mkv"), 0, 1, 0, 2));
                        wait([&] { return !exporter->running(); });
                        CHECK(exporter->message().contains(QStringLiteral("Turned.cube")) && !QFile::exists(file("away.mkv")));
                        std::filesystem::rename(file("from/away"), editor.looks() / "Turned.cube");
                        CHECK(QMetaObject::invokeMethod(removal, "click"));
                        CHECK(!removal->isVisible() && !strength->isVisible() && chosenLook->property("text") != QStringLiteral("Turned"));
                        CHECK(clips(editor, 1)[0].look == Look{} && middle() == hidden);
                    }
                    auto* blend = named(window->contentItem(), QStringLiteral("blend"));
                    tab("image");
                    CHECK(blend && blend->isVisible() && blend->property("currentIndex") == 0 && timeline->blend() == 0);
                    const auto screened = [](int a, int b) { return 255 - (255 - a) * (255 - b) / 255; };
                    timeline->setBlend(static_cast<int>(Blend::Screen));
                    CHECK(clips(editor, 1)[0].blend == Blend::Screen && clips(editor, 0)[0].blend == Blend::Normal && blend->property("currentIndex") == 1);
                    const QColor lighter = middle();
                    save("window-blend.png");
                    CHECK(std::abs(lighter.red() - screened(warm.red(), hidden.red())) < 6 && std::abs(lighter.green() - screened(warm.green(), hidden.green())) < 6 && std::abs(lighter.blue() - screened(warm.blue(), hidden.blue())) < 6);
                    CHECK(exporter->start(url("blended.mkv"), 0, 1, 0, 2));
                    wait([&] { return !exporter->running(); });
                    auto blended = std::move(VideoReader::open(file("blended.mkv"), 0)).value();
                    const auto lit = toImage(*blended.read(0), blended.info(), 160, 320);
                    CHECK(lit && std::abs(static_cast<int>(lit->pixels[160 * 160 + 80] >> 16 & 255) - lighter.red()) < 8 && std::abs(static_cast<int>(lit->pixels[160 * 160 + 80] & 255) - lighter.blue()) < 8);
                    timeline->setBlend(7);
                    CHECK(clips(editor, 1)[0].blend == Blend::Screen && blend->property("currentIndex") == 1);
                    timeline->setBlend(static_cast<int>(Blend::Multiply));
                    const QColor product = middle();
                    CHECK(std::abs(product.red() - warm.red() * hidden.red() / 255) < 6 && std::abs(product.blue() - warm.blue() * hidden.blue() / 255) < 6);
                    CHECK(editor.openProject(url("upright")));
                    timeline->goTo(0);
                    QTest::mouseClick(window, Qt::LeftButton, {}, at(5, 0));
                }
            }
            timeline->goTo(70); // not on the clip
            wait([&] { return preview->settled(); });
            CHECK(!named(window->contentItem(), QStringLiteral("fill"))->isEnabled());
        }
        // The files of the project, used again at the playhead.
        {
            CHECK(place.mkdir(QStringLiteral("again")) && editor.createProject(url("again")) && editor.media().isEmpty());
            const auto reading = [&] { wait([&] { return !editor.importing(); }); };
            CHECK(editor.importMedia({url("picture.mkv"), url("noise.wav"), url("play/both.mkv")}));
            reading();
            auto* list = named(window->contentItem(), QStringLiteral("media"));
            CHECK(list && !list->isVisible());
            const QSize size = window->size();
            window->resize(1000, 660);
            wait([&] { return list->isVisible(); });
            const auto names = [&] { QStringList all; for (const auto& entry : editor.media()) all.push_back(entry.toMap()[QStringLiteral("name")].toString()); return all; };
            CHECK(names() == QStringList({"picture.mkv", "noise.wav", "both.mkv"}));
            // Those with a picture show it.
            const auto shows = [&](int index) {
                auto* adds = named(window->contentItem(), QStringLiteral("put%1").arg(index));
                auto* small = adds ? adds->parentItem()->findChild<Thumbnail*>() : nullptr;
                return small && small->filled();
            };
            wait([&] { return shows(0) && shows(2) && !shows(1); });
            const auto assets = editor.sequence()->assets.size();
            const auto imported = digest(*editor.sequence());
            CHECK(assets == 4 && editor.sequence()->tracks.size() == 2 && clips(editor, 0).size() == 2);
            goTo(20);
            const auto press = [&](const char* name) {
                // The list is laid out once the button stays in place.
                QTest::qWait(50);
                QPoint spot;
                int still = 0;
                wait([&] {
                    const auto* add = named(window->contentItem(), QLatin1String(name));
                    const QPoint now = add && add->isEnabled() ? add->mapToScene({add->width() / 2, add->height() / 2}).toPoint() : QPoint();
                    still = !now.isNull() && now == spot ? still + 1 : 0;
                    spot = now;
                    return still >= 3;
                });
                QTest::mouseClick(window, Qt::LeftButton, {}, spot);
                if (!editor.importing()) std::fprintf(stderr, "%s at %d, %d: %s\n", name, spot.x(), spot.y(), qPrintable(editor.message()));
                CHECK(editor.importing());
                reading();
            };
            // There is a picture and a sound at this frame, so both parts go on new tracks.
            press("put2");
            CHECK(editor.sequence()->tracks.size() == 4 && clips(editor, 2).size() == 1 && clips(editor, 3).size() == 1);
            CHECK(clips(editor, 2)[0].frames == (Range{20, 110}) && clips(editor, 3)[0].frames == (Range{20, 110}) && clips(editor, 2)[0].link == clips(editor, 3)[0].link);
            CHECK(editor.sequence()->assets.size() == assets && timeline->playhead() == 20 && onScreen() == 0);
            // The tab of the linked sound selects it, and one of the picture comes back.
            QTest::mouseClick(window, Qt::LeftButton, {}, at(30, 2));
            CHECK(timeline->selected() == clips(editor, 2)[0].id);
            tab("sound");
            CHECK(timeline->selected() == clips(editor, 3)[0].id && named(window->contentItem(), QStringLiteral("volume"))->isVisible());
            tab("color");
            CHECK(timeline->selected() == clips(editor, 2)[0].id && named(window->contentItem(), QStringLiteral("brightness"))->isVisible());
            // Where the top track has room, there is no new one.
            goTo(110);
            press("put0");
            CHECK(editor.sequence()->tracks.size() == 4 && clips(editor, 2).size() == 2 && clips(editor, 2)[1].frames == (Range{110, 200}) && onScreen() == 0);
            save("window-media.png");
            // Room on a lower track only, where the picture would be hidden.
            goTo(90);
            press("put0");
            CHECK(editor.sequence()->tracks.size() == 5 && clips(editor, 0).size() == 2 && clips(editor, 4)[0].frames == (Range{90, 180}) && onScreen() == 0);
            CHECK(editor.undo() && editor.undo() && editor.undo() && editor.sequence()->tracks.size() == 5 && names().size() == 3); // the empty tracks stay
            CHECK(clips(editor, 0).size() == 2 && digest(*editor.sequence()) != imported);
            // A file that is gone is marked and refused.
            CHECK(QFile::rename(place.filePath(QStringLiteral("noise.wav")), place.filePath(QStringLiteral("away.wav"))));
            editor.checkMedia();
            QTest::qWait(50);
            CHECK(editor.media()[1].toMap()[QStringLiteral("missing")].toBool() && !named(window->contentItem(), QStringLiteral("put1"))->isEnabled());
            CHECK(!editor.addMedia(editor.media()[1].toMap()[QStringLiteral("file")].toString(), 0) && !editor.addMedia(QStringLiteral("other.wav"), 0) && !editor.importing());
            CHECK(QFile::rename(place.filePath(QStringLiteral("away.wav")), place.filePath(QStringLiteral("noise.wav"))));
            window->resize(size);
            wait([&] { return !list->isVisible(); });
        }
        // A recording with a mix and two separate sounds: they wait on muted tracks.
        {
            mux(file("apart.mkv"), {file("picture.mkv"), file("noise.wav"), file("sound.wav"), file("noise.wav")});
            CHECK(place.mkdir(QStringLiteral("apart")) && editor.createProject(url("apart")));
            const auto take = [&] { CHECK(editor.importMedia({url("apart.mkv")})); wait([&] { return !editor.importing(); }); };
            take();
            CHECK(editor.message().contains(QStringLiteral("2 more sound")));
            const auto states = [&] { std::string all; for (const auto& track : editor.sequence()->tracks) all += track->kind == TrackKind::Video ? 'V' : track->state.muted ? 'm' : 'A'; return all; };
            CHECK(states() == "VAmm");
            for (std::size_t t = 0; t < 4; ++t) {
                const Clip& clip = clips(editor, t)[0];
                CHECK(clip.link && clip.link == clips(editor, 0)[0].link && editor.sequence()->assets.at(clip.asset).stream == static_cast<int>(t));
                CHECK(clip.frames == (t == 2 ? Range{0, 30} : Range{0, 90})); // one of them is short
            }
            // The same tracks again, and one move for all of them.
            take();
            CHECK(states() == "VAmm" && clips(editor, 2).size() == 2 && clips(editor, 2)[1].frames == (Range{90, 120}) && clips(editor, 3)[1].frames == (Range{90, 180}));
            CHECK(editor.apply(MoveClip{clips(editor, 0)[1].id, 10}) && clips(editor, 3)[1].frames == (Range{100, 190}) && editor.undo());
            // Another file has to bring the same sounds. One with a single sound does not.
            const auto swap = [&](const char* name) {
                CHECK(editor.openProject(folder)); // closes the files, a moment later
                wait([&] { return QFile::rename(place.filePath(QStringLiteral("apart.mkv")), place.filePath(QStringLiteral("hidden-apart.mkv"))); });
                CHECK(editor.openProject(url("apart")));
                CHECK(editor.missing().size() == 1 && editor.replaceMedia(url(name)));
                wait([&] { return !editor.importing(); });
                CHECK(QFile::rename(place.filePath(QStringLiteral("hidden-apart.mkv")), place.filePath(QStringLiteral("apart.mkv"))));
                return editor.missing().isEmpty();
            };
            CHECK(!swap("play/both.mkv"));
            CHECK(editor.message().contains(QStringLiteral("does not fit")));
            CHECK(QFile::copy(place.filePath(QStringLiteral("apart.mkv")), place.filePath(QStringLiteral("apart2.mkv"))) && swap("apart2.mkv"));
            for (std::size_t t = 0; t < 4; ++t) CHECK(editor.sequence()->assets.at(clips(editor, t)[0].asset).stream == static_cast<int>(t));
            // At the playhead, the first sound never lands on a muted track, although one has room.
            goTo(130);
            CHECK(editor.addMedia(editor.media()[0].toMap()[QStringLiteral("file")].toString(), 130));
            wait([&] { return !editor.importing(); });
            CHECK(states() == "VAmmVAm" && clips(editor, 5)[0].frames == (Range{130, 220}) && clips(editor, 2)[2].frames == (Range{130, 160}));
        }
        // A screen and two cameras in one file. The cameras are small, above the screen.
        {
            mux(file("cameras.mkv"), {file("picture.mkv"), file("picture.mkv"), file("noise.wav"), file("picture.mkv")});
            CHECK(place.mkdir(QStringLiteral("cameras")) && editor.createProject(url("cameras")));
            const auto take = [&](std::int64_t frame) {
                CHECK(frame < 0 ? editor.importMedia({url("cameras.mkv")}) : editor.addMedia(editor.media()[0].toMap()[QStringLiteral("file")].toString(), frame));
                wait([&] { return !editor.importing(); });
            };
            const auto kinds = [&] { std::string all; for (const auto& track : editor.sequence()->tracks) all += track->kind == TrackKind::Video ? 'V' : 'A'; return all; };
            take(-1);
            CHECK(editor.message().contains(QStringLiteral("2 more picture")) && kinds() == "VVVA");
            for (const auto& [track, stream] : {std::pair{0u, 0}, std::pair{1u, 1}, std::pair{2u, 3}, std::pair{3u, 2}}) {
                const Clip& clip = clips(editor, track)[0];
                CHECK(clip.link && clip.link == clips(editor, 0)[0].link && editor.sequence()->assets.at(clip.asset).stream == stream && clip.frames == (Range{0, 90}));
            }
            CHECK(clips(editor, 0)[0].placement == Placement{} && editor.sequence()->width == fixtureWidth);
            const Placement right = clips(editor, 1)[0].placement, left = clips(editor, 2)[0].placement;
            CHECK(right.scale == Rational(3, 10) && right.x == Rational(8, 25) && right.y == Rational(8, 25) && left.x == Rational(-8, 25) && left.y == right.y);
            goTo(5);
            save("window-cameras.png");
            // The same tracks again after the end. In between, new ones above everything.
            take(-1);
            CHECK(kinds() == "VVVA" && clips(editor, 2).size() == 2 && clips(editor, 2)[1].frames == (Range{90, 180}));
            take(50);
            CHECK(kinds() == "VVVAVVVA" && clips(editor, 4)[0].placement == Placement{} && clips(editor, 6)[0].placement == left);
            // Never below the screen, although the lowest track has room.
            CHECK(editor.apply(std::vector<InsertClip>{{editor.sequence()->tracks[1]->id, {{}, {}, clips(editor, 1)[0].asset, {300, 310}, Rational{0}, Rational{1}, false}}}));
            take(290);
            CHECK(kinds() == "VVVAVVVAVV" && clips(editor, 0).size() == 2 && clips(editor, 6)[1].placement == Placement{} && clips(editor, 8)[0].placement == right && clips(editor, 9)[0].placement == left);
            // Another file has to bring all three.
            const auto swap = [&](const char* name) {
                CHECK(editor.openProject(folder)); // closes the files, a moment later
                wait([&] { return QFile::rename(place.filePath(QStringLiteral("cameras.mkv")), place.filePath(QStringLiteral("hidden-cameras.mkv"))); });
                CHECK(editor.openProject(url("cameras")));
                CHECK(editor.missing().size() == 1 && editor.replaceMedia(url(name)));
                wait([&] { return !editor.importing(); });
                CHECK(QFile::rename(place.filePath(QStringLiteral("hidden-cameras.mkv")), place.filePath(QStringLiteral("cameras.mkv"))));
                return editor.missing().isEmpty();
            };
            CHECK(!swap("play/both.mkv") && editor.message().contains(QStringLiteral("does not fit")));
            CHECK(QFile::copy(place.filePath(QStringLiteral("cameras.mkv")), place.filePath(QStringLiteral("cameras2.mkv"))) && swap("cameras2.mkv"));
            CHECK(editor.sequence()->assets.at(clips(editor, 1)[0].asset).stream == 1 && editor.sequence()->assets.at(clips(editor, 2)[0].asset).stream == 3);
        }
        // Subtitles, read after the picture that sets the frame rate.
        const auto put = [&](const char* name, const QByteArray& content) {
            QFile target(place.filePath(QLatin1String(name)));
            CHECK(target.open(QIODevice::WriteOnly) && target.write(content) == content.size());
        };
        const auto load = [&](const QList<QUrl>& urls) {
            CHECK(editor.importMedia(urls));
            wait([&] { return !editor.importing(); });
        };
        { // Subtitles from speech, with a process that hears a word in every loud part.
            AudioFixture voice;
            const auto say = [&](double begin, double finish) {
                voice.samples.resize(static_cast<std::size_t>(begin * 48000) * 2);
                voice.samples.resize(static_cast<std::size_t>(finish * 48000) * 2, .5f);
            };
            say(1, 1.5);
            say(3, 3.4);
            say(3.5, 3.9);
            voice.samples.resize(48000 * 2 * 5);
            write(file("voice.wav"), voice);
            CHECK(place.mkdir(QStringLiteral("speech")) && editor.createProject(url("speech")));
            load({url("voice.wav")});
            auto* dialog = window->findChild<QObject*>(QStringLiteral("speechDialog"));
            auto* speech = window->findChild<Speech*>(QStringLiteral("speech"));
            CHECK(dialog && speech && speech->able() && !speech->ready() && !speech->start() && speech->message().contains(QStringLiteral("model")));
            CHECK(QMetaObject::invokeMethod(dialog, "open"));
            wait([&] { return dialog->property("opened").toBool(); });
            const auto shows = [&](const char* name) {
                auto* item = named(window->contentItem(), QLatin1String(name));
                return item && item->isVisible();
            };
            CHECK(shows("chooseModel") && !shows("listen"));
            save("window-speech-model.png");
            put("wrong", "another file");
            CHECK(speech->useModel(url("wrong")));
            wait([&] { return !speech->running(); });
            CHECK(!speech->ready() && speech->message().contains(QStringLiteral("not the right file")) && QDir(models.filePath(QStringLiteral("speech"))).isEmpty());
            CHECK(!speech->useModel(QUrl(QStringLiteral("file://server/share/model"))) && speech->useModel(url("nothing.bin")));
            wait([&] { return !speech->running(); });
            CHECK(!speech->ready() && speech->message().contains(QStringLiteral("nothing.bin")));
            put("downloaded", "a model");
            CHECK(speech->useModel(url("downloaded")));
            wait([&] { return !speech->running(); });
            CHECK(speech->ready() && speech->message().isEmpty() && shows("listen") && !shows("chooseModel"));
            CHECK(QDir(models.filePath(QStringLiteral("speech"))).entryList(QDir::Files) == QStringList{QStringLiteral("model")});

            // The same sound again, as music that gives way to the voice.
            const std::int64_t aSecond = editor.sequence()->rate.num() / editor.sequence()->rate.den();
            CHECK(editor.addMedia(QString::fromStdString(editor.sequence()->assets.at(clips(editor, editor.sequence()->tracks.size() - 1)[0].asset).file), 4 * aSecond));
            wait([&] { return !editor.importing(); });
            const auto music = clips(editor, editor.sequence()->tracks.size() - 1)[0].id;
            CHECK(editor.apply(SetUnder{{music}, 12}));
            const std::size_t tracks = editor.sequence()->tracks.size();
            CHECK(speech->start() && !speech->start() && speech->running() && LongWork::count() == 1);
            wait([&] { return !speech->running(); });
            CHECK(editor.sequence()->tracks.size() == tracks + 1 && speech->message().contains(QStringLiteral("2 subtitle")));
            const auto cues = clips(editor, tracks);
            CHECK(cues.size() == 2 && std::abs(cues[0].frames.start - aSecond) <= 1 && std::abs(cues[0].frames.end - 2 * aSecond) <= 1);
            CHECK(std::abs(cues[1].frames.start - 3 * aSecond) <= 1 && cues[1].text.content.find(' ') != std::string::npos && cues[1].text.box);
            wait([&] { return !dialog->property("visible").toBool(); }); // the window closes by itself
            CHECK(timeline->playhead() == cues[0].frames.start);
            CHECK(editor.undo() && clips(editor, tracks).empty());
            // Only a part, with times in the whole edit.
            CHECK(speech->start(2 * aSecond, 5 * aSecond));
            wait([&] { return !speech->running(); });
            CHECK(clips(editor, tracks + 1).size() == 1 && std::abs(clips(editor, tracks + 1)[0].frames.start - 3 * aSecond) <= 1);
            CHECK(!speech->start(aSecond * 100) && !speech->running());
            // An edit meanwhile, a stop, and nobody who speaks.
            listener.hang = static_cast<int>(listener.parts.size());
            const auto now = editor.sequence();
            CHECK(QMetaObject::invokeMethod(dialog, "open") && speech->start());
            wait([&] { return dialog->property("opened").toBool() && shows("speechProgress"); });
            save("window-speech.png");
            CHECK(QMetaObject::invokeMethod(dialog, "close"));
            wait([&] { return !dialog->property("visible").toBool(); });
            CHECK(!speech->running() && speech->message().isEmpty() && editor.sequence() == now && LongWork::count() == 0);
            listener.hang = -1;
            CHECK(speech->start() && editor.setMarker(1, QStringLiteral("x")));
            wait([&] { return !speech->running(); });
            CHECK(speech->message().contains(QStringLiteral("changed")) && editor.sequence()->tracks.size() == tracks + 2);
            CHECK(speech->start(0, aSecond / 2));
            wait([&] { return !speech->running(); });
            CHECK(speech->message().contains(QStringLiteral("No voice")) && editor.sequence()->tracks.size() == tracks + 2);
        }
        put("a.SRT", "1\r\n00:00:01,001 --> 00:00:02,002\r\n\xc3\xa9t\xc3\xa9\r\n\r\n2\r\n00:00:02,002 --> 00:00:02,503\r\n<i>two</i>\r\nlines\r\n");
        CHECK(place.mkdir(QStringLiteral("subtitles")) && editor.createProject(url("subtitles")));
        load({url("a.SRT"), url("picture.mkv")});
        CHECK(editor.sequence()->rate == Rational(30000, 1001) && editor.sequence()->tracks.size() == 2 && timeline->playhead() == 30);
        CHECK(editor.message().contains(QStringLiteral("2 subtitle")));
        const auto lines = clips(editor, 1);
        CHECK(lines.size() == 2 && lines[0].frames == (Range{30, 60}) && lines[1].frames == (Range{60, 75}) && lines[0].text.content == "\xc3\xa9t\xc3\xa9" && lines[1].text.content == "two\nlines");
        goTo(40);
        save("window-subtitles.png");
        looksOfLetters(editor, *timeline, *window, at(40, 1));
        // One look for all of them, in one edit.
        const auto subtitles = digest(*editor.sequence());
        QTest::mouseClick(window, Qt::LeftButton, {}, at(40, 1));
        timeline->setText(QStringLiteral("size"), 12);
        timeline->place(QStringLiteral("y"), 30);
        auto* look = named(window->contentItem(), QStringLiteral("styleTrack"));
        CHECK(look && look->isVisible() && QMetaObject::invokeMethod(look, "click"));
        CHECK(clips(editor, 1)[1].text == (Text{"two\nlines", Rational(3, 25), lines[0].text.color, lines[0].text.box}) && clips(editor, 1)[1].placement.y == Rational(3, 10));
        CHECK(editor.message().contains(QStringLiteral("1 text")) && clips(editor, 1)[1].frames == lines[1].frames);
        CHECK(QMetaObject::invokeMethod(look, "click") && editor.message().contains(QStringLiteral("already")));
        // A movement that differs only in how it starts and stops is copied too.
        timeline->setMoving(true);
        CHECK(QMetaObject::invokeMethod(look, "click") && clips(editor, 1)[1].path.size() == 1);
        timeline->setSmooth(true);
        CHECK(clips(editor, 1)[0].smooth && QMetaObject::invokeMethod(look, "click") && clips(editor, 1)[1].smooth);
        for (int i = 0; i < 4; ++i) CHECK(editor.undo());
        CHECK(editor.undo() && clips(editor, 1)[1] == lines[1] && editor.undo() && editor.undo() && digest(*editor.sequence()) == subtitles);
        CHECK(editor.exportSubtitles(url("b.srt")) && !editor.exportSubtitles(url("b.txt")) && !editor.exportSubtitles(QUrl(QStringLiteral("file://server/share/a.srt"))));
        const auto content = files->read(file("b.srt"), 10'000);
        CHECK(content == "1\r\n00:00:01,001 --> 00:00:02,002\r\n\xc3\xa9t\xc3\xa9\r\n\r\n2\r\n00:00:02,002 --> 00:00:02,503\r\ntwo\r\nlines\r\n\r\n");
        CHECK(!QFile::exists(place.filePath(QStringLiteral("b.srt.librestory-partial"))));
        CHECK(editor.undo() && clips(editor, 1).empty() && !editor.exportSubtitles(url("b.srt")) && files->read(file("b.srt"), 10'000) == content);
        // Other encodings, and files that are not subtitles.
        put("old.srt", "00:01 --> 00:02\n\x80 \xe9 \x93");
        load({url("old.srt")});
        CHECK(clips(editor, 2)[0].text.content == "\xe2\x82\xac \xc3\xa9 \xe2\x80\x9c");
        const QString wide = QStringLiteral("\ufeff00:01 --> 00:02\nwide");
        put("wide.srt", QByteArray(reinterpret_cast<const char*>(wide.utf16()), wide.size() * 2));
        load({url("wide.srt")});
        CHECK(clips(editor, 3)[0].text.content == "wide");
        put("none.srt", "nothing");
        load({url("none.srt")});
        CHECK(editor.sequence()->tracks.size() == 4 && editor.message().contains(QStringLiteral("no subtitles")));
        load({url("missing.srt")});
        CHECK(editor.sequence()->tracks.size() == 4 && editor.message().contains(QStringLiteral("missing.srt")));

        // Media that moved, with another name and with the same one.
        {
            const auto wait4 = [&] { wait([&] { return !editor.importing(); }); };
            const auto rename = [&](const char* old, const char* now) { wait([&] { return QFile::rename(place.filePath(QLatin1String(old)), place.filePath(QLatin1String(now))); }); };
            auto* bar = named(window->contentItem(), QStringLiteral("missing"));
            CHECK(place.mkdir(QStringLiteral("lost")) && place.mkdir(QStringLiteral("drive")) && place.mkdir(QStringLiteral("drive/a")) && place.mkdir(QStringLiteral("drive/b")));
            mux(file("lost/film.mkv"), {file("picture.mkv"), file("sound.wav")});
            CHECK(QFile::copy(place.filePath(QStringLiteral("sound.wav")), place.filePath(QStringLiteral("lost/voice.wav"))));
            CHECK(editor.createProject(url("lost")));
            load({url("lost/film.mkv"), url("lost/voice.wav")});
            CHECK(bar && editor.missing().isEmpty() && !bar->isVisible() && !editor.findMedia(url("drive")) && goTo(7) == 7);
            const auto original = editor.sequence();
            CHECK(editor.openProject(folder) && editor.missing().isEmpty()); // closes the files, a moment later
            rename("lost/film.mkv", "drive/b/FILM.mkv");
            rename("lost/voice.wav", "drive/other.wav");
            put("drive/a/film.mkv", "damaged"); // the first one of that name
            CHECK(editor.openProject(url("lost")));
            CHECK(editor.missing() == QStringList({"film.mkv", "voice.wav"}) && bar->isVisible());
            goTo(7);
            save("window-missing.png");
            CHECK(preview->message().contains(QStringLiteral("film.mkv")));
            CHECK(editor.findMedia(url("lost")) && !editor.findMedia(url("drive")));
            wait4();
            CHECK(editor.missing().size() == 2 && editor.message().contains(QStringLiteral("No missing file")) && digest(*editor.sequence()) == digest(*original));
            CHECK(editor.findMedia(url("drive")));
            wait4();
            CHECK(editor.missing() == QStringList({"voice.wav"}) && editor.message().contains(QStringLiteral("1 media")) && editor.saved());
            CHECK(goTo(7) == 7 && clips(editor, 0) == original->tracks[0]->clips);
            // A file without the sound, and one that is too short.
            for (const char* wrong : {"picture.mkv", "short.wav"}) {
                if (wrong[0] == 's') {
                    AudioFixture brief = sound;
                    brief.samples.resize(brief.samples.size() / 4 * 2);
                    write(file(wrong), brief);
                }
                CHECK(editor.replaceMedia(url(wrong)));
                wait4();
                CHECK(editor.missing().size() == 1 && editor.message().contains(QStringLiteral("does not fit")));
            }
            CHECK(!editor.replaceMedia(QUrl(QStringLiteral("file://server/share/a.wav"))) && editor.replaceMedia(url("drive/other.wav")));
            wait4();
            CHECK(editor.missing().isEmpty() && !bar->isVisible());
            const auto after = editor.sequence();
            CHECK(editor.openProject(folder) && editor.openProject(url("lost")) && digest(*editor.sequence()) == digest(*after) && editor.missing().isEmpty());
            // Gone and back again while the project is open. Nothing plays it, so it is not held.
            rename("drive/other.wav", "drive/gone.wav");
            editor.checkMedia();
            CHECK(editor.missing() == QStringList({"other.wav"}));
            rename("drive/gone.wav", "drive/other.wav");
            editor.checkMedia();
            CHECK(editor.missing().isEmpty());
        }

        // A picture that gives way to text does not hide the track below.
        Session mix = *Session::restore(empty, 1, 1);
        const AssetId reel = *mix.addAsset({Rational{0}, Rational(90 * 1001, 30000), file("picture.mkv").generic_string(), 0});
        const TrackId under = mix.addTrack(TrackKind::Video), above = mix.addTrack(TrackKind::Video);
        Clip title{{}, {}, reel, {20, 40}, Rational{0}, Rational{1}, false};
        title.levels.crossfade = 10;
        title.text.content = "a";
        CHECK(mix.apply(mix.revision(), std::vector<InsertClip>{{under, {{}, {}, reel, {0, 40}, Rational(27 * 1001, 30000), Rational{1}, false}},
                                                                {above, {{}, {}, reel, {10, 20}, Rational(1001, 30000), Rational{1}, false}},
                                                                {above, title}}));
        CHECK(place.mkdir(QStringLiteral("mix")));
        CHECK(ProjectStore::create(files, file("mix"), mix));
        CHECK(editor.openProject(url("mix")) && goTo(15) == 6 && goTo(35) == 62);
        goTo(25); // picture 16 over picture 52, which also has bit 2
        const QImage mixed = part(window->grabWindow());
        CHECK(mixed.pixelColor(112 * mixed.width() / fixtureWidth, 48 * mixed.height() / fixtureHeight).lightness() > 100);
    }

    // Two tracks show different times of one file. The numbers tell them apart.
    {
        Sequence empty;
        empty.rate = Rational(30000, 1001);
        empty.width = fixtureWidth;
        empty.height = fixtureHeight;
        Session layers = *Session::restore(empty, 1, 1);
        const AssetId film = *layers.addAsset({Rational{0}, Rational(90 * 1001, 30000), file("picture.mkv").generic_string(), 0});
        const TrackId lower = layers.addTrack(TrackKind::Video), upper = layers.addTrack(TrackKind::Video);
        const Clip base{{}, {}, film, {0, 40}, Rational{0}, Rational{1}, false};
        Clip above = base;
        above.frames = {10, 40};
        above.sourceIn = Rational(50 * 1001, 30000);
        CHECK(layers.apply(layers.revision(), std::vector<InsertClip>{{lower, base}, {upper, above}}));
        CHECK(place.mkdir(QStringLiteral("layers")));
        CHECK(ProjectStore::create(files, file("layers"), layers));
        CHECK(editor.openProject(url("layers")));
        CHECK(goTo(5) == 5 && goTo(12) == 52 && goTo(39) == 79);
        // The buttons before the tracks hide, isolate and lock. The top track is the first line.
        const auto press = [&](const char* name) {
            auto* button = named(window->contentItem(), QLatin1String(name));
            CHECK(button);
            QTest::mouseClick(window, Qt::LeftButton, {}, button->mapToScene({button->width() / 2, button->height() / 2}).toPoint());
            CHECK(editor.saved() && named(window->contentItem(), QLatin1String(name)) == button); // the same one, which can keep the focus
        };
        const auto shade = [&](std::int64_t frame, std::size_t track) {
            const QImage shown = window->grabWindow();
            return shown.pixelColor((at(frame, track) + QPoint(0, 15)) * shown.devicePixelRatio()); // the strip below the pictures
        };
        CHECK(goTo(12) == 52);
        // Both clips show their own part of the file, and the list of media shows it too.
        const auto pictured = [&](std::int64_t frame, std::size_t track) {
            const QImage shown = window->grabWindow();
            return shown.pixelColor((at(frame, track) + QPoint(0, 5)) * shown.devicePixelRatio()) != shade(frame, track);
        };
        wait([&] { return timeline->thumbnails().settled() && pictured(30, 0) && pictured(30, 1); });
        for (const int number : {0, 10, 50, 77}) {
            const Thumbnails::Key key{file("picture.mkv"), 0, static_cast<std::int64_t>((number + .5) * 1001 / 30000 * Thumbnails::perSecond)};
            timeline->thumbnails().want(&key, {key});
            wait([&] { return timeline->thumbnails().settled(); });
            const QImage small = timeline->thumbnails().nearest(key);
            int value = 0;
            for (int bit = 0; bit < 8; ++bit)
                if (small.pixelColor((48 + bit * 32) * small.width() / fixtureWidth, 48 * small.height() / fixtureHeight).lightness() > 125) value |= 1 << bit;
            CHECK(small.height() == Thumbnails::height && value == number);
            timeline->thumbnails().want(&key, {});
        }
        press("muted0");
        CHECK(onScreen() == 12 && shade(20, 1) == QColor(0x3a, 0x40, 0x48) && !pictured(30, 1) && pictured(30, 0) && shade(20, 0) == QColor(0x30, 0x59, 0x81));
        save("window-tracks.png");
        press("solo1");
        press("muted0");
        CHECK(onScreen() == 12 && shade(20, 1) == QColor(0x3a, 0x40, 0x48));
        press("solo1");
        CHECK(onScreen() == 52 && !editor.canUndo());
        press("locked0");
        CHECK(!editor.apply(MoveClip{clips(editor, 1)[0].id, 5}) && editor.message().contains(QStringLiteral("locked")));
        CHECK(editor.openProject(folder) && editor.openProject(url("layers")) && editor.sequence()->tracks[1]->state == TrackState{.locked = true});
        QTest::qWait(50); // the lines move
        press("locked0");
        CHECK(editor.sequence()->tracks[1]->state == TrackState{} && goTo(12) == 52);
        // Speed and direction. A slower clip gets longer.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(5, 0));
        auto* speed = named(window->contentItem(), QStringLiteral("speed"));
        auto* backwards = named(window->contentItem(), QStringLiteral("reversed"));
        tab("time");
        CHECK(speed && speed->property("value") == 1000 && backwards && !backwards->property("checked").toBool());
        timeline->setLevel(QStringLiteral("speed"), 200);
        CHECK(clips(editor, 0)[0].frames == (Range{0, 20}) && speed->property("value") == 2000 && goTo(5) == 10);
        for (int frame = 0; frame < 10; ++frame) CHECK(goTo(frame) == 2 * frame); // evenly, although the file rounds its times
        timeline->setLevel(QStringLiteral("speed"), 50);
        CHECK(clips(editor, 0)[0].frames == (Range{0, 80}) && goTo(6) == 3 && goTo(7) == 3);
        CHECK(editor.undo() && editor.undo() && speed->property("value") == 1000);
        CHECK(QMetaObject::invokeMethod(backwards, "click") && clips(editor, 0)[0].reversed && backwards->property("checked").toBool());
        CHECK(goTo(5) == 34 && goTo(0) == 39);
        timeline->setLevel(QStringLiteral("speed"), 200);
        CHECK(clips(editor, 0)[0].reversed && goTo(0) == 39 && goTo(5) == 29 && editor.undo());
        CHECK(QMetaObject::invokeMethod(backwards, "click") && !clips(editor, 0)[0].reversed && !backwards->property("checked").toBool());
        CHECK(goTo(5) == 5 && editor.undo() && backwards->property("checked").toBool() && editor.undo() && !editor.canUndo());
        // From one speed to another. The number of the picture shows where it is in the file.
        auto* slower = named(window->contentItem(), QStringLiteral("endSpeed"));
        CHECK(slower && slower->isVisible() && slower->property("value") == 1000);
        timeline->setLevel(QStringLiteral("endSpeed"), 300);
        CHECK(clips(editor, 0)[0].frames == (Range{0, 20}) && speed->property("value") == 1000 && slower->property("value") == 3000 && editor.canUndo());
        for (int frame = 0; frame < 10; ++frame) { // another picture lies above the rest
            const double lowest = frame + .05 * frame * frame, highest = frame + 1 + .05 * (frame + 1) * (frame + 1);
            const int shown = goTo(frame);
            CHECK(shown >= static_cast<int>(std::floor(lowest)) && shown < highest);
        }
        timeline->setLevel(QStringLiteral("speed"), 50); // the end stays
        save("window-ramp.png");
        CHECK(speed->property("value") == 500 && slower->property("value") == 3000 && clips(editor, 0)[0].frames.end == 22);
        CHECK(QMetaObject::invokeMethod(backwards, "click") && speed->property("value") == 3000 && slower->property("value") == 500);
        for (int frame = 0; frame < 10; ++frame) { // back from 38.5, first three pictures at a time
            const double highest = 38.5 - 3 * frame + 2.5 / 44 * frame * frame, lowest = highest - 3 + 2.5 / 44 * (2 * frame + 1);
            const int shown = goTo(frame);
            CHECK(shown < highest && shown >= static_cast<int>(std::floor(lowest)));
        }
        for (int i = 0; i < 3; ++i) CHECK(editor.undo());
        CHECK(!editor.canUndo() && speed->property("value") == 1000 && slower->property("value") == 1000);
        // A picture that stands still, by key. It is selected, and its length moves the rest.
        CHECK(goTo(7) == 7);
        timeline->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_H);
        auto* stands = named(window->contentItem(), QStringLiteral("held"));
        const auto rest = [&] { return clips(editor, 0)[2].frames; };
        const int two = static_cast<int>(std::lround(2 * timeline->framesPerSecond()));
        CHECK(clips(editor, 0).size() == 3 && rest() == (Range{7 + two, 40 + two}) && stands->isVisible() && stands->property("value") == 20 && !speed->isVisible() && !backwards->isVisible());
        for (const int frame : {7, 8, 6 + two}) CHECK(goTo(frame) == 7);
        CHECK(goTo(6) == 6 && goTo(8 + two) == 8);
        timeline->setLevel(QStringLiteral("held"), 2.5);
        const int more = static_cast<int>(std::lround(2.5 * timeline->framesPerSecond()));
        CHECK(rest() == (Range{7 + more, 40 + more}) && goTo(6 + more) == 7 && goTo(8 + more) == 8);
        // Another picture instead, one by one.
        timeline->slipSelected(3);
        CHECK(goTo(7) == 10 && goTo(6 + more) == 10);
        CHECK(editor.undo() && editor.undo() && editor.undo() && !editor.canUndo() && clips(editor, 0).size() == 1);
        // A picture that is alone and as large as the canvas is still placed.
        Placement half;
        half.top = Rational(1, 2); // where the number is drawn
        CHECK(goTo(5) == 5 && editor.apply(PlaceClip{clips(editor, 0)[0].id, half}) && onScreen() == 0);
        CHECK(editor.undo() && onScreen() == 5);
        const ClipId id = clips(editor, 1)[0].id;
        const auto put = [&](auto change) {
            Placement placement;
            change(placement);
            CHECK(editor.apply(PlaceClip{id, placement}));
            return onScreen();
        };
        // Picture 12 has bits 2 and 3 set, picture 52 has bits 2, 4 and 5.
        CHECK(goTo(12) == 52);
        CHECK(put([](Placement& p) { p.opacity = Rational{0}; }) == 12);
        CHECK(put([](Placement& p) { p.left = Rational(1, 2); }) == ((12 & 15) | (52 & 240)));
        CHECK(put([](Placement& p) { p.x = Rational{-1}; }) == 12);
        CHECK(put([](Placement& p) { p.opacity = Rational(1, 2); }) == -1); // bits in one picture only are gray
        save("window-layers.png");
        CHECK(put([](Placement&) {}) == 52);
        for (int i = 0; i < 5; ++i) CHECK(editor.undo());
        CHECK(!editor.canUndo() && onScreen() == 52);
        for (const int frame : {38, 11, 9, 25, 10}) CHECK(goTo(frame) == (frame < 10 ? frame : frame + 40));

        // A new track on top, and a clip that moves to it and back in one edit each.
        timeline->goTo(0);
        CHECK(editor.addTrack(true) && editor.saved() && timeline->trackNames() == QStringList({"V3", "V2", "V1"}));
        QTest::qWait(50); // the lines move down
        const auto state = digest(*editor.sequence());
        const auto drag = [&](QPoint begin, QPoint finish) {
            QTest::mousePress(window, Qt::LeftButton, {}, begin);
            QTest::mouseMove(window, (begin + finish) / 2);
            QTest::mouseMove(window, finish);
            save("window-drag.png");
            QTest::mouseRelease(window, Qt::LeftButton, {}, finish);
        };
        const QPoint low = at(20, 0), up = at(20, 2);
        drag(low, up);
        CHECK(clips(editor, 0).empty() && clips(editor, 2).size() == 1 && clips(editor, 2)[0].frames == base.frames);
        CHECK(timeline->playhead() == 0 && goTo(20) == 20); // the lower clip now hides the other one
        CHECK(editor.undo() && digest(*editor.sequence()) == state);
        drag(low, at(20, 1)); // taken by the other clip
        CHECK(digest(*editor.sequence()) == state && !editor.message().isEmpty());
        // A click near the edge of a line that shakes does not change the track.
        const QPoint edge = at(20, 1) - QPoint(0, 21); // below the empty track
        drag(edge, edge - QPoint(0, 3));
        CHECK(digest(*editor.sequence()) == state);

        // The fields change the selected picture only.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(5, 0));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(12, 1));
        CHECK(goTo(12) == 52);
        CHECK(timeline->selected() == id && timeline->placement()[QStringLiteral("scale")] == 100.);
        const auto type = [&](const char* field, const char* value) {
            auto* box = named(window->contentItem(), QLatin1String(field));
            CHECK(box && box->isEnabled());
            box->property("contentItem").value<QQuickItem*>()->forceActiveFocus();
            QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
            for (const char* c = value; *c; ++c) QTest::keyClick(window, *c);
            QTest::keyClick(window, Qt::Key_Return);
        };
        tab("image");
        type("opacity", "0");
        CHECK(clips(editor, 1)[0].placement.opacity == Rational{0} && onScreen() == 12);
        type("opacity", "100");
        type("left", "50");
        CHECK(clips(editor, 1)[0].placement.left == Rational(1, 2) && onScreen() == ((12 & 15) | (52 & 240)));
        save("window-placement.png");
        type("right", "50"); // nothing would be left
        CHECK(clips(editor, 1)[0].placement.right == Rational{0} && !editor.message().isEmpty());
        CHECK(named(window->contentItem(), QStringLiteral("right"))->property("value") == 0); // shows what is stored
        QTest::keyClick(window, Qt::Key_Z, Qt::ControlModifier);
        CHECK(clips(editor, 1)[0].placement == Placement{} && timeline->placement()[QStringLiteral("left")] == 0.);
        { // The slider shows each step on the picture, and all of them are one edit.
            const auto unmoved = digest(*editor.sequence());
            auto* slider = named(window->contentItem(), QStringLiteral("opacitySlider"));
            auto* reset = named(window->contentItem(), QStringLiteral("opacityReset"));
            CHECK(slider && reset && !reset->isEnabled() && slider->property("value") == 1.);
            const QSize small = window->size();
            window->resize(1100, 740);
            QTest::qWait(200);
            const auto along = [&](double part) { return slider->mapToScene({6 + part * (slider->width() - 12), slider->height() / 2}).toPoint(); };
            QTest::mousePress(window, Qt::LeftButton, {}, along(1));
            for (const double part : {.8, .5}) {
                QTest::mouseMove(window, along(part));
                wait([&] { return std::abs(timeline->placement()[QStringLiteral("opacity")].toDouble() - 100 * part) < 200 / slider->width(); }); // two pixels
            }
            QTest::mouseMove(window, along(0));
            QTest::mouseRelease(window, Qt::LeftButton, {}, along(0)); // at once, before the next step
            CHECK(clips(editor, 1)[0].placement.opacity == Rational{0} && onScreen() == 12 && reset->isEnabled());
            save("window-slider.png");
            CHECK(editor.undo() && digest(*editor.sequence()) == unmoved && !reset->isEnabled() && slider->property("value") == 1. && editor.redo());
            // The button beside it brings the usual value back.
            QTest::mouseClick(window, Qt::LeftButton, {}, reset->mapToScene({9, 13}).toPoint());
            CHECK(clips(editor, 1)[0].placement == Placement{} && !reset->isEnabled() && editor.undo() && editor.undo() && digest(*editor.sequence()) == unmoved);
            window->resize(small);
            QTest::qWait(200);
        }
        CHECK(clips(editor, 0)[0].placement == Placement{});
        // The mouse in the preview: one drag moves, a corner resizes, and each is one edit.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(12, 1));
        CHECK(goTo(12) == 52);
        auto* outline = named(window->contentItem(), QStringLiteral("outline"));
        const QRectF canvas = preview->canvas();
        const auto edges = [&] { return QRectF(outline->position(), outline->size()); };
        const auto near = [](const QRectF& a, const QRectF& b) {
            return std::abs(a.x() - b.x()) < 1 && std::abs(a.y() - b.y()) < 1 && std::abs(a.width() - b.width()) < 1 && std::abs(a.height() - b.height()) < 1;
        };
        const auto pull = [&](QPointF grip, QPointF by) {
            const QPoint begin = preview->mapToScene(grip).toPoint(), finish = (preview->mapToScene(grip) + by).toPoint();
            QTest::mousePress(window, Qt::LeftButton, {}, begin);
            QTest::mouseMove(window, (begin + finish) / 2);
            QTest::mouseMove(window, finish);
            save("window-outline.png");
            QTest::mouseRelease(window, Qt::LeftButton, {}, finish);
        };
        CHECK(outline && outline->isVisible() && near(edges(), canvas));
        const auto untouched = digest(*editor.sequence());
        pull(canvas.center(), {3, 2}); // a click that shakes
        pull(canvas.center(), {0, 0});
        CHECK(digest(*editor.sequence()) == untouched);
        // Half the size, by the corner at the bottom right.
        const QPointF inside = canvas.bottomRight() - QPointF(3, 3), middle = canvas.center();
        pull(inside, (middle - inside) / 2);
        const Placement halved = clips(editor, 1)[0].placement;
        CHECK(halved.x == Rational{0} && halved.y == Rational{0} && std::abs(100 * halved.scale.num() - 50 * halved.scale.den()) <= halved.scale.den());
        wait([&] { return preview->settled(); });
        CHECK(near(edges(), {middle - QPointF(canvas.width(), canvas.height()) / 4, canvas.size() / 2}));
        // A quarter of the canvas to the left, straight although the hand is not.
        pull(middle, {-canvas.width() / 4, 4});
        const Placement aside = clips(editor, 1)[0].placement;
        CHECK(aside.y == Rational{0} && aside.scale == halved.scale && std::abs(100 * aside.x.num() + 25 * aside.x.den()) <= aside.x.den());
        wait([&] { return preview->settled(); });
        CHECK(std::abs(edges().center().x() - (middle.x() - canvas.width() / 4)) < 1.5);
        // Away from the middle, which attracts the picture, a shaking click changes nothing either.
        const auto settledAside = digest(*editor.sequence());
        pull(edges().center(), {4, 0});
        CHECK(digest(*editor.sequence()) == settledAside);
        // The outline follows a crop, and hides with the picture.
        timeline->place(QStringLiteral("left"), 50);
        CHECK(std::abs(edges().width() - canvas.width() / 4) < 1.5);
        timeline->goTo(50);
        wait([&] { return preview->settled(); });
        CHECK(!outline->isVisible());
        timeline->goTo(12);
        for (int i = 0; i < 3; ++i) CHECK(editor.undo());
        CHECK(digest(*editor.sequence()) == untouched && goTo(12) == 52 && near(edges(), canvas));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(5, 0)); // another clip is chosen, below this one
        wait([&] { return preview->settled(); });

        // Fades, in seconds. The picture of the lower track shines through.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(12, 1));
        CHECK(!timeline->levels().contains(QStringLiteral("volume")) && timeline->levels()[QStringLiteral("fadeIn")] == 0.);
        type("fadeIn", "0,3"); // whole frames: nine of them
        CHECK(clips(editor, 1)[0].levels == (Levels{Rational{1}, 9, 0}));
        // Bit 5 is white above and black below, so its gray is the share of light.
        const auto light = [&](int frame) {
            goTo(frame);
            const QImage grabbed = window->grabWindow();
            const QSizeF size = QSizeF(fixtureWidth, fixtureHeight).scaled(preview->size(), Qt::KeepAspectRatio);
            const QPointF corner = preview->mapToScene({(preview->width() - size.width()) / 2, (preview->height() - size.height()) / 2});
            const QPointF block(48 + 5 * 32, 48);
            const double code = grabbed.pixelColor(((corner + block * size.width() / fixtureWidth) * grabbed.devicePixelRatio()).toPoint()).greenF();
            return code <= 0.04045 ? code / 12.92 : std::pow((code + 0.055) / 1.055, 2.4);
        };
        for (const int frame : {10, 12, 14, 18, 19}) {
            const double share = std::min(1., (frame - 10 + .5) / 9);
            if (std::abs(light(frame) - share) > 0.02) std::fprintf(stderr, "frame %d: light %.3f instead of %.3f\n", frame, light(frame), share);
            CHECK(std::abs(light(frame) - share) <= 0.02);
        }
        type("fadeOut", "99"); // no more than what is left
        CHECK(clips(editor, 1)[0].levels == (Levels{Rational{1}, 9, 21}) && goTo(39) == 39);
        save("window-fades.png");
        CHECK(clips(editor, 1)[0].frames == (Range{10, 40}));
        timeline->resetSelected();
        CHECK(clips(editor, 1)[0].levels == Levels{} && goTo(10) == 50);
        { // Turned and mirrored. The blocks are where a turned picture has them, see fixture.hpp.
            const auto bright = [&](double x, double y) { // from the middle, in pixels of the canvas
                const QImage grabbed = window->grabWindow();
                const double zoom = QSizeF(fixtureWidth, fixtureHeight).scaled(preview->size(), Qt::KeepAspectRatio).width() / fixtureWidth;
                return grabbed.pixelColor(((preview->mapToScene({preview->width() / 2, preview->height() / 2}) + QPointF(x, y) * zoom) * grabbed.devicePixelRatio()).toPoint()).lightness();
            };
            goTo(10); // shows 50: the bits 1, 4 and 5
            const QPointF lit(80 - 160, 48 - 88), dark(112 - 160, 48 - 88);
            CHECK(bright(lit.x(), lit.y()) > 190 && bright(dark.x(), dark.y()) < 60);
            tab("image");
            auto* mirror = named(window->contentItem(), QStringLiteral("mirrored"));
            CHECK(mirror && mirror->isVisible() && !mirror->property("checked").toBool() && timeline->mirrored() == 0);
            QMetaObject::invokeMethod(mirror, "clicked");
            CHECK(clips(editor, 1)[0].mirrored && mirror->property("checked").toBool());
            onScreen();
            CHECK(bright(-lit.x(), lit.y()) > 190 && bright(-dark.x(), dark.y()) < 60 && bright(lit.x(), lit.y()) < 60);
            timeline->setMirrored(0);
            type("turn", "180");
            onScreen();
            CHECK(clips(editor, 1)[0].placement.turn == Rational{180} && bright(-lit.x(), -lit.y()) > 190 && bright(-dark.x(), -dark.y()) < 60);
            auto* quarter = named(window->contentItem(), QStringLiteral("quarter"));
            QMetaObject::invokeMethod(quarter, "clicked");
            onScreen();
            CHECK(clips(editor, 1)[0].placement.turn == Rational{-90} && bright(lit.y(), -lit.x()) > 190 && bright(dark.y(), -dark.x()) < 60);
            // It fits on its side, and then fills the canvas.
            preview->fit(false);
            CHECK(timeline->placement()[QStringLiteral("scale")].toDouble() > 54.8 && timeline->placement()[QStringLiteral("scale")].toDouble() <= 55);
            onScreen();
            save("window-turned.png");
            timeline->set(QStringLiteral("turn"), 30);
            preview->fit(true);
            CHECK(timeline->placement()[QStringLiteral("scale")].toDouble() > 177.4 && timeline->placement()[QStringLiteral("scale")].toDouble() < 178.5); // (320 sin 30 + 176 cos 30) / 176
            onScreen();
            for (const int x : {-157, 157})
                for (const int y : {-85, 85}) CHECK(bright(x, y) > 100 && bright(x, y) < 160); // the gray around the blocks
            // The outline turns with it, and dragging still follows the mouse.
            const QPoint hold = outline->mapToScene({outline->width() / 2, outline->height() / 2}).toPoint();
            QTest::mousePress(window, Qt::LeftButton, {}, hold);
            for (const int step : {10, 20, 30}) QTest::mouseMove(window, hold + QPoint(step, 0));
            QTest::mouseRelease(window, Qt::LeftButton, {}, hold + QPoint(30, 0));
            CHECK(clips(editor, 1)[0].placement.x > Rational{0} && clips(editor, 1)[0].placement.y == Rational{0} && clips(editor, 1)[0].placement.turn == Rational{30});
            timeline->resetSelected();
            CHECK(clips(editor, 1)[0].placement == Placement{} && goTo(10) == 50);
            // A round camera with a border. The picture below shows at its corners.
            auto* square = named(window->contentItem(), QStringLiteral("square"));
            QMetaObject::invokeMethod(square, "clicked");
            const Placement cropped = clips(editor, 1)[0].placement;
            CHECK(cropped.left == Rational(9, 40) && cropped.right == cropped.left && cropped.top == Rational{0}); // 176 of 320 stay
            preview->square();
            CHECK(clips(editor, 1)[0].placement == cropped);
            type("round", "100");
            type("border", "5");
            timeline->setEdge(QStringLiteral("borderColor"), QColor(255, 0, 0));
            CHECK(clips(editor, 1)[0].edge == (Edge{Rational{1}, Rational(1, 20), 0xff0000}));
            onScreen();
            const auto red = [&](double x, double y) {
                const QImage grabbed = window->grabWindow();
                const double zoom = QSizeF(fixtureWidth, fixtureHeight).scaled(preview->size(), Qt::KeepAspectRatio).width() / fixtureWidth;
                const QColor spot = grabbed.pixelColor(((preview->mapToScene({preview->width() / 2, preview->height() / 2}) + QPointF(x, y) * zoom) * grabbed.devicePixelRatio()).toPoint());
                return spot.red() > 200 && spot.green() < 60;
            };
            CHECK(red(-84, 0) && red(84, 0) && red(0, -84) && red(59, 59) && !red(75, 75) && !red(-70, 0) && !red(-95, 0));
            save("window-round.png");
            for (int i = 0; i < 4; ++i) CHECK(editor.undo());
            CHECK(clips(editor, 1)[0].edge == Edge{} && clips(editor, 1)[0].placement == Placement{} && goTo(10) == 50);
        }
        // A crossfade between two places of one file. Both show at once.
        CHECK(editor.apply(SplitClip{id, 20}));
        const ClipId later = clips(editor, 1)[1].id;
        CHECK(editor.apply(SlipClip{later, Rational(-52 * 1001, 30000)}));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(25, 1));
        CHECK(timeline->selected() == later && goTo(19) == 59 && goTo(20) == 8);
        type("crossfade", "0,3");
        CHECK(clips(editor, 1)[1].levels == (Levels{Rational{1}, 0, 0, 9}));
        for (const int frame : {20, 21, 22, 23}) // bit 5 is white in pictures 60 to 63 and black in 8 to 11
            CHECK(std::abs(light(frame) - (1 - (frame - 20 + .5) / 9)) <= 0.02);
        save("window-crossfade.png");
        { // Other ways to the next picture. Halfway, 12 comes and 64 goes. Each bit is a block, see fixture.hpp.
            auto* way = named(window->contentItem(), QStringLiteral("crossing"));
            tab("time");
            CHECK(way && way->isVisible() && way->property("currentIndex") == 0);
            const auto turn = [&](Crossing crossing) {
                timeline->setCrossing(static_cast<int>(crossing));
                CHECK(clips(editor, 1)[1].crossing == crossing && way->property("currentIndex") == static_cast<int>(crossing));
                return goTo(24);
            };
            CHECK(turn(Crossing::WipeRight) == 64 + 12 && turn(Crossing::WipeLeft) == 0 && turn(Crossing::WipeDown) == 12 && turn(Crossing::WipeUp) == 64);
            save("window-wipe.png");
            const auto bright = [&](double x, double y) { // in pixels of the canvas
                const QImage grabbed = window->grabWindow();
                const QSizeF size = QSizeF(fixtureWidth, fixtureHeight).scaled(preview->size(), Qt::KeepAspectRatio);
                const QPointF corner = preview->mapToScene({(preview->width() - size.width()) / 2, (preview->height() - size.height()) / 2});
                return grabbed.pixelColor(((corner + QPointF(x, y) * size.width() / fixtureWidth) * grabbed.devicePixelRatio()).toPoint()).lightness();
            };
            const double wide = fixtureWidth / 2., high = fixtureHeight / 2.; // how far both have gone
            turn(Crossing::PushLeft);
            CHECK(bright(112 + wide, 48) > 190 && bright(240 - wide, 48) > 190 && bright(208 - wide, 48) < 60);
            turn(Crossing::PushRight);
            CHECK(bright(240 - wide, 48) < 60 && bright(208 - wide, 48) < 60 && bright(48 + wide, 48) < 60);
            turn(Crossing::PushUp);
            CHECK(bright(112, 48 + high) > 190 && bright(48, 48 + high) < 60);
            turn(Crossing::PushDown);
            CHECK(bright(240, 48 + high) > 190 && bright(112, 48 + high) < 60);
            save("window-push.png");
            CHECK(goTo(19) == 59 && goTo(29) == 17); // nothing before and after
            timeline->setCrossing(9);
            CHECK(clips(editor, 1)[1].crossing == Crossing::PushDown);
            for (int i = 0; i < 8; ++i) CHECK(editor.undo());
            CHECK(clips(editor, 1)[1].crossing == Crossing::Mix && clips(editor, 1)[1].levels.crossfade == 9);
        }
        CHECK(goTo(29) == 17 && goTo(19) == 59);
        // Not possible at the first clip, and the window says why.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(15, 1));
        timeline->setLevel(QStringLiteral("crossfade"), 1);
        CHECK(clips(editor, 1)[0].levels == Levels{} && editor.message().contains(QStringLiteral("directly before")));
        for (int i = 0; i < 3; ++i) CHECK(editor.undo());
        CHECK(goTo(20) == 60);
        QTest::mouseClick(window, Qt::LeftButton, {}, at(12, 1));

        timeline->removeSelected();
        CHECK(timeline->placement().isEmpty() && timeline->levels().isEmpty() && editor.undo());
    }

    // A decoder that stops takes down one track. The other one stays visible.
    {
        Sequence empty;
        empty.rate = Rational(30000, 1001);
        empty.width = fixtureWidth;
        empty.height = fixtureHeight;
        Session broken = *Session::restore(empty, 1, 1);
        const Rational length(90 * 1001, 30000);
        const AssetId film = *broken.addAsset({Rational{0}, length, file("picture.mkv").generic_string(), 0});
        const AssetId bad = *broken.addAsset({Rational{0}, length, file("crash.mkv").generic_string(), 0});
        const TrackId lower = broken.addTrack(TrackKind::Video), upper = broken.addTrack(TrackKind::Video);
        CHECK(broken.apply(broken.revision(), std::vector<InsertClip>{{lower, {{}, {}, film, {0, 40}, Rational{0}, Rational{1}, false}},
                                                                      {upper, {{}, {}, bad, {10, 40}, Rational{0}, Rational{1}, false}}}));
        CHECK(place.mkdir(QStringLiteral("broken")) && ProjectStore::create(files, file("broken"), broken));
        CHECK(editor.openProject(url("broken")));
        CHECK(goTo(5) == 5 && preview->message().isEmpty());
        for (const int frame : {12, 13, 30}) CHECK(goTo(frame) == frame && preview->message().contains(QStringLiteral("decoder stop")));
        CHECK(goTo(6) == 6 && preview->message().isEmpty());
    }

    // Export. Every picture and every sample is read back from the file.
    auto* exporter = window->findChild<Exporter*>();
    CHECK(exporter && !exporter->running());
    {
        Sequence empty;
        empty.rate = Rational(30000, 1001);
        empty.width = fixtureWidth;
        empty.height = fixtureHeight;
        Session cut = *Session::restore(empty, 1, 1);
        const Rational length(90 * 1001, 30000);
        const AssetId film = *cut.addAsset({Rational{0}, length, file("picture.mkv").generic_string(), 0});
        const AssetId tone = *cut.addAsset({Rational{0}, length, file("noise.wav").generic_string(), 0});
        const TrackId lower = cut.addTrack(TrackKind::Video), upper = cut.addTrack(TrackKind::Video);
        const TrackId voice = cut.addTrack(TrackKind::Audio);
        const auto moment = [](int frame) { return Rational(frame * 1001, 30000); };
        CHECK(cut.apply(cut.revision(), std::vector<InsertClip>{
            {lower, {{}, {}, film, {3, 40}, moment(0), Rational{1}, false}},
            {lower, {{}, {}, film, {45, 60}, moment(20), Rational{1}, false}},
            {upper, {{}, {}, film, {10, 20}, moment(70), Rational{1}, false}},
            {voice, {{}, {}, tone, {5, 50}, moment(30), Rational{1}, false}}}));
        const auto expected = [](int frame) {
            if (frame >= 10 && frame < 20) return 70 + frame - 10;
            if (frame >= 3 && frame < 40) return frame - 3;
            if (frame >= 45) return 20 + frame - 45;
            return 0; // black, as picture 0
        };
        CHECK(place.mkdir(QStringLiteral("cut")) && ProjectStore::create(files, file("cut"), cut));
        CHECK(editor.openProject(url("cut")));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(20, 2));
        CHECK(timeline->levels()[QStringLiteral("volume")] == 100. && timeline->placement().isEmpty());
        auto* volume = named(window->contentItem(), QStringLiteral("volume"));
        CHECK(volume && volume->isVisible() && !named(window->contentItem(), QStringLiteral("scale"))->isVisible());
        timeline->setLevel(QStringLiteral("volume"), 50);
        CHECK(clips(editor, 2)[0].levels.volume == Rational(1, 2) && volume->property("value") == 500);
        auto* balance = named(window->contentItem(), QStringLiteral("balance"));
        CHECK(balance && balance->isVisible() && balance->property("value") == 0);
        timeline->setLevel(QStringLiteral("balance"), -25);
        CHECK(clips(editor, 2)[0].levels == (Levels{Rational(1, 2), 0, 0, 0, Rational(-1, 4)}) && balance->property("value") == -250);
        timeline->setLevel(QStringLiteral("volume"), -1); // only a balance goes below zero
        timeline->setLevel(QStringLiteral("balance"), -101);
        CHECK(clips(editor, 2)[0].levels == (Levels{Rational(1, 2), 0, 0, 0, Rational(-1, 4)}));
        CHECK(editor.undo() && balance->property("value") == 0);
        // A low cut goes to all parts of the recording, in one edit.
        {
            auto* low = named(window->contentItem(), QStringLiteral("lowCut"));
            CHECK(low && low->isVisible() && low->property("value") == 0);
            const auto parts = [&](std::int64_t hz) { return std::ranges::all_of(clips(editor, 2), [&](const Clip& c) { return c.levels.lowCut == hz; }); };
            CHECK(editor.apply(SplitClip{clips(editor, 2)[0].id, clips(editor, 2)[0].frames.start + 5}) && clips(editor, 2).size() >= 2);
            timeline->setLevel(QStringLiteral("lowCut"), 80);
            CHECK(parts(80) && low->property("value") == 800 && clips(editor, 2)[0].levels.volume == Rational(1, 2));
            timeline->setLevel(QStringLiteral("lowCut"), 4);
            CHECK(parts(10) && low->property("value") == 100);
            timeline->setLevel(QStringLiteral("lowCut"), 900);
            CHECK(parts(500));
            // So does less noise.
            auto* denoise = named(window->contentItem(), QStringLiteral("denoise"));
            timeline->setLevel(QStringLiteral("denoise"), 12);
            CHECK(denoise && denoise->isVisible() && denoise->property("value") == 120 && std::ranges::all_of(clips(editor, 2), [](const Clip& c) { return c.levels.denoise == 12; }));
            CHECK(editor.undo() && denoise->property("value") == 0);
            // And each part of the tone, which leaves the others alone.
            for (const char* name : {"bass", "clarity", "treble"}) timeline->setLevel(QLatin1String(name), name[0] == 'b' ? -20 : name[0] == 'c' ? 3 : 2);
            CHECK(std::ranges::all_of(clips(editor, 2), [](const Clip& c) { return c.levels.tone == Tone{-12, 3, 2}; }));
            CHECK(named(window->contentItem(), QStringLiteral("bass"))->property("value") == -120 && named(window->contentItem(), QStringLiteral("treble"))->isVisible());
            CHECK(editor.undo() && editor.undo() && editor.undo() && clips(editor, 2)[0].levels.tone == Tone{});
            // So does the place where it seems to be. Its amount is only offered with one.
            {
                auto* room = named(window->contentItem(), QStringLiteral("room"));
                auto* amount = named(window->contentItem(), QStringLiteral("space"));
                const auto there = [&](Space space) { return std::ranges::all_of(clips(editor, 2), [&](const Clip& c) { return c.levels.space == space; }); };
                CHECK(room && amount && room->isVisible() && !amount->isVisible() && room->property("currentIndex") == 0);
                CHECK(QMetaObject::invokeMethod(room, "activated", Q_ARG(int, 2)) && there({Room::Hall, 30}));
                CHECK(amount->isVisible() && amount->property("value") == 300 && room->property("currentIndex") == 2);
                timeline->setLevel(QStringLiteral("space"), 55);
                timeline->setLevel(QStringLiteral("room"), 3);
                CHECK(there({Room::Echo, 55}) && room->property("currentIndex") == 3);
                timeline->setLevel(QStringLiteral("space"), 0);
                CHECK(there({Room::Echo, 1}));
                timeline->setLevel(QStringLiteral("room"), 0);
                CHECK(there({}) && !amount->isVisible());
                for (int i = 0; i < 5; ++i) CHECK(editor.undo());
                CHECK(there({}) && room->property("currentIndex") == 0);
            }
            // So does the way music goes under a voice.
            auto* under = named(window->contentItem(), QStringLiteral("under"));
            timeline->setLevel(QStringLiteral("under"), 12);
            CHECK(under && under->isVisible() && under->property("value") == 120 && std::ranges::all_of(clips(editor, 2), [](const Clip& c) { return c.levels.under == 12; }));
            CHECK(editor.undo() && under->property("value") == 0);
            // A new speed keeps the pitch, until the box is cleared. It stays cleared at the next speed.
            auto* pitch = named(window->contentItem(), QStringLiteral("keepPitch"));
            tab("time");
            CHECK(pitch && !pitch->isVisible());
            const auto keeps = [&] {
                const Clip chosenPart = *std::ranges::find(clips(editor, 2), timeline->selected(), &Clip::id);
                CHECK(pitch->isVisible() == (chosenPart.speed != Rational{1}) && (!pitch->isVisible() || pitch->property("checked").toBool() == chosenPart.levels.keepPitch));
                return chosenPart.levels.keepPitch;
            };
            timeline->setLevel(QStringLiteral("speed"), 125);
            CHECK(keeps() && QMetaObject::invokeMethod(pitch, "click") && !keeps());
            timeline->setLevel(QStringLiteral("speed"), 150);
            CHECK(!keeps() && QMetaObject::invokeMethod(pitch, "click") && keeps());
            timeline->resetSelected(); // the speed stays, and so does this
            CHECK(keeps());
            for (int i = 0; i < 5; ++i) CHECK(editor.undo());
            CHECK(!keeps());
            CHECK(editor.undo() && editor.undo() && editor.undo() && parts(0) && editor.undo() && clips(editor, 2)[0].levels.volume == Rational(1, 2));
        }
        const auto partial = [&](const char* name) { return QFile::exists(place.filePath(QLatin1String(name)) + QStringLiteral(".librestory-partial")); };
        const auto finish = [&] { wait([&] { return !exporter->running(); }); };
        const auto samples = [&](int frame) { return *sampleBoundary(frame, empty.rate, 48000); };
        for (const char* name : {"out.mkv", "out été.mp4"}) {
            const QString target = place.filePath(QString::fromUtf8(name));
            CHECK(exporter->start(QUrl::fromLocalFile(target)) && exporter->running() && !exporter->start(QUrl::fromLocalFile(target)) && exporter->message().contains(QStringLiteral("already")));
            CHECK(editor.apply(SplitClip{clips(editor, 0)[0].id, 30}) && editor.undo()); // editing goes on
            finish();
            if (!exporter->succeeded()) std::fprintf(stderr, "%s\n", qPrintable(exporter->message()));
            CHECK(exporter->succeeded() && exporter->message().contains(QStringLiteral("Exported")));
            CHECK(!QFile::exists(target + QStringLiteral(".librestory-partial")));
            const std::filesystem::path written = target.toStdWString();
            auto reader = std::move(VideoReader::open(written, 0)).value();
            CHECK(reader.size() == 60);
            for (int frame = 0; frame < 60; ++frame) {
                const auto shownPicture = toImage(*reader.read(static_cast<std::size_t>(frame)), reader.info(), fixtureWidth, fixtureHeight);
                CHECK(shownPicture && shownPicture->width == fixtureWidth && shownPicture->height == fixtureHeight);
                int value = 0;
                for (int bit = 0; bit < 16; ++bit) {
                    const auto pixel = static_cast<std::size_t>((48 + bit / 8 * 64) * fixtureWidth + 48 + bit % 8 * 32);
                    if ((shownPicture->pixels[pixel] >> 8 & 255) > 125) value |= 1 << bit;
                }
                if (value != expected(frame)) std::fprintf(stderr, "%s frame %d shows %d\n", name, frame, value);
                CHECK(value == expected(frame));
            }
            auto heardBack = std::move(AudioReader::open(written, 1)).value();
            CHECK(heardBack.start() == 0 && heardBack.end() == samples(60));
            const auto block = *heardBack.read(0, static_cast<int>(samples(60)));
            if (target.endsWith(QStringLiteral("mkv")))
                for (std::int64_t i = 0; i < samples(60) * 2; ++i) {
                    const std::int64_t source = i - samples(5) * 2 + samples(30) * 2;
                    const bool sounds = i >= samples(5) * 2 && i < samples(50) * 2;
                    // The first and the last 5 ms are soft, because the recording was cut there.
                    const std::int64_t inside = std::min(i - samples(5) * 2, samples(50) * 2 - 1 - i) / 2;
                    const double soft = !sounds || inside >= 240 ? 1 : (1 - std::cos(std::numbers::pi * (static_cast<double>(inside) + .5) / 240)) / 2;
                    const double want = sounds ? soft * static_cast<double>(noise.samples[static_cast<std::size_t>(source)]) / 2 : 0;
                    CHECK(std::abs(static_cast<double>(block.samples[static_cast<std::size_t>(i)]) - want) <= (soft == 1 ? 0 : 2e-7)); // of 24 bits
                }
        }

        // A part of the edit, at half the size, chosen in the window.
        {
            QTest::mouseClick(window, Qt::LeftButton, {}, at(20, 1));
            const auto mark = [&](int frame, Qt::Key key) {
                timeline->goTo(frame);
                QTest::keyClick(window, key);
            };
            mark(30, Qt::Key_O);
            mark(40, Qt::Key_I); // after the end, so the end goes
            CHECK(timeline->markIn() == 40 && timeline->markOut() == -1);
            mark(12, Qt::Key_I);
            mark(47, Qt::Key_O);
            CHECK(timeline->markIn() == 12 && timeline->markOut() == 48);
            auto* options = window->findChild<QObject*>(QStringLiteral("exportOptions"));
            CHECK(options && QMetaObject::invokeMethod(options, "open"));
            QTest::qWait(300);
            save("window-export.png");
            CHECK(options->property("first") == 12 && options->property("end") == 48 && exporter->canvasSide() == 176);
            auto* kind = window->findChild<QObject*>(QStringLiteral("format"));
            CHECK(kind && kind->setProperty("currentIndex", 4) && options->property("first") == static_cast<int>(timeline->playhead())); // a picture
            save("window-export-picture.png");
            CHECK(kind->setProperty("currentIndex", 0) && options->property("first") == 12);
            CHECK(QMetaObject::invokeMethod(options, "close"));
            QTest::qWait(300);
            CHECK(exporter->estimate(0, 1, 12, 48) > 2 * exporter->estimate(0, .2, 12, 48) && exporter->estimate(0, 1, 60, -1) == 0);
            CHECK(!exporter->start(url("part.mkv"), 0, 0) && !exporter->start(url("part.mkv"), 0, 1, 60, 90));
            CHECK(exporter->message().contains(QStringLiteral("between the marks")));
            CHECK(exporter->start(url("part.mkv"), 88, 1, 12, 48));
            finish();
            CHECK(exporter->succeeded());
            { // The sound alone is the same sound.
                CHECK(exporter->start(url("part.wav"), 88, 1, 12, 48));
                finish();
                CHECK(exporter->succeeded() && !partial("part.wav") && !VideoReader::open(file("part.wav"), 0));
                auto alone = std::move(AudioReader::open(file("part.wav"), 0)).value();
                auto beside = std::move(AudioReader::open(file("part.mkv"), 1)).value();
                const int many = static_cast<int>(alone.end());
                CHECK(alone.rate() == beside.rate() && alone.end() == beside.end() && std::abs(many - 36. * alone.rate() / timeline->framesPerSecond()) <= 1);
                CHECK(QFileInfo(place.filePath(QStringLiteral("part.wav"))).size() == 44 + 6 * many);
                const auto result = alone.read(0, many), aside = beside.read(0, many);
                CHECK(result && aside && result->channels == 2 && result->samples.size() == aside->samples.size());
                float loudest = 0;
                for (std::size_t i = 0; i < result->samples.size(); ++i) {
                    CHECK(std::abs(result->samples[i] - aside->samples[i]) < 1e-6f);
                    loudest = std::max(loudest, std::abs(result->samples[i]));
                }
                CHECK(loudest > .01f);
                files->full = true;
                CHECK(exporter->start(url("part.wav")));
                finish();
                files->full = false;
                CHECK(!exporter->succeeded() && QFileInfo(place.filePath(QStringLiteral("part.wav"))).size() == 44 + 6 * many && !partial("part.wav"));
            }
            { // One picture is the one of the film, without loss.
                auto lossless = std::move(VideoReader::open(file("out.mkv"), 0)).value();
                for (const int frame : {5, 17, 49}) {
                    CHECK(exporter->start(url("shot.png"), 0, 1, frame, -1, -14));
                    finish();
                    CHECK(exporter->succeeded() && exporter->message().endsWith(QStringLiteral("shot.png")) && !partial("shot.png"));
                    const QImage shot(place.filePath(QStringLiteral("shot.png")));
                    CHECK(shot.size() == QSize(fixtureWidth, fixtureHeight) && !shot.hasAlphaChannel());
                    int value = 0;
                    for (int bit = 0; bit < 16; ++bit) if (qGreen(shot.pixel(48 + bit % 8 * 32, 48 + bit / 8 * 64)) > 125) value |= 1 << bit;
                    CHECK(value == expected(frame));
                    const auto same = toImage(*lossless.read(static_cast<std::size_t>(frame)), lossless.info(), fixtureWidth, fixtureHeight);
                    int most = 0;
                    for (int y = 0; y < fixtureHeight; ++y)
                        for (int x = 0; x < fixtureWidth; ++x) {
                            const QRgb one = shot.pixel(x, y), other = same->pixels[static_cast<std::size_t>(y * fixtureWidth + x)];
                            most = std::max({most, std::abs(qRed(one) - qRed(other)), std::abs(qGreen(one) - qGreen(other)), std::abs(qBlue(one) - qBlue(other))});
                        }
                    std::fprintf(stderr, "picture %d: off by at most %d from the film\n", frame, most);
                }
                CHECK(exporter->start(url("half.png"), 88, 1, 17));
                finish();
                CHECK(exporter->succeeded() && QImage(place.filePath(QStringLiteral("half.png"))).size() == QSize(160, 88));
                CHECK(exporter->start(url("early.png"), 0, 1, 2)); // nothing is there yet
                finish();
                CHECK(!exporter->succeeded() && exporter->message().contains(QStringLiteral("no picture at this place")) && !QFile::exists(place.filePath(QStringLiteral("early.png"))));
                CHECK(!exporter->start(url("late.png"), 0, 1, 60) && exporter->message().contains(QStringLiteral("no picture at this place")));
                files->full = true;
                CHECK(exporter->start(url("half.png")));
                finish();
                files->full = false;
                CHECK(!exporter->succeeded() && QImage(place.filePath(QStringLiteral("half.png"))).width() == 160 && !partial("half.png"));
            }
            for (const auto& [share, spent, words] : {std::tuple{.5, 2., "50 %"}, {.005, 100., "0 %"}, {.25, 10., "25 %, about 30 s left"}, {.5, 52., "50 %, about 55 s left"},
                                                         {.5, 60., "50 %, about 1 min left"}, {.1, 60., "10 %, about 9 min left"}, {.01, 60., "1 %, about 1 h 39 min left"}, {1., 60., "100 %"}})
                CHECK(Exporter::progress(share, spent) == QLatin1String(words));
            auto reader = std::move(VideoReader::open(file("part.mkv"), 0)).value();
            CHECK(reader.size() == 36 && reader.info().width == 160 && reader.info().height == 88);
            for (int frame = 0; frame < 36; ++frame) {
                const auto half = toImage(*reader.read(static_cast<std::size_t>(frame)), reader.info(), 160, 88);
                int value = 0;
                for (int bit = 0; bit < 16; ++bit)
                    if ((half->pixels[static_cast<std::size_t>((24 + bit / 8 * 32) * 160 + 24 + bit % 8 * 16)] >> 8 & 255) > 125) value |= 1 << bit;
                CHECK(value == expected(frame + 12));
            }
            auto heardBack = std::move(AudioReader::open(file("part.mkv"), 1)).value();
            CHECK(heardBack.start() == 0 && heardBack.end() == samples(48) - samples(12));
            const auto block = *heardBack.read(0, 40000);
            for (std::int64_t i = 0; i < 80000; ++i)
                CHECK(block.samples[static_cast<std::size_t>(i)] ==
                      noise.samples[static_cast<std::size_t>(i + (samples(12) - samples(5) + samples(30)) * 2)] / 2);
            timeline->clearMarks();
            CHECK(timeline->markIn() == -1 && timeline->markOut() == -1);
        }

        // What could go wrong leaves an earlier export as it was, and no rest.
        const auto bytes = [&](const char* name) {
            QFile content(place.filePath(QLatin1String(name)));
            return content.open(QIODevice::ReadOnly) ? content.readAll() : QByteArray();
        };
        const QByteArray good = bytes("out.mkv"), source = bytes("picture.mkv");
        const auto untouched = [&] { return bytes("out.mkv") == good && !partial("out.mkv"); };
        CHECK(!exporter->start(url("picture.mkv")) && exporter->message().contains(QStringLiteral("used by this project")));
        CHECK(!exporter->start(url("PICTURE.MKV")) && bytes("picture.mkv") == source);
        CHECK(!exporter->start(url("out.avi")) && !exporter->start(QUrl(QStringLiteral("file://server/share/a.mp4"))));
        files->full = true;
        CHECK(exporter->start(url("out.mkv")));
        finish();
        CHECK(!exporter->succeeded() && exporter->message().contains(QStringLiteral("disk")) && untouched());
        files->full = false;
        {
            const auto taken = std::filesystem::path(place.filePath(QStringLiteral("out.mkv")).toStdWString());
            auto playing = std::move(VideoReader::open(taken, 0)).value(); // another program shows it
            CHECK(exporter->start(url("out.mkv")));
            finish();
            CHECK(!exporter->succeeded());
        }
        CHECK(untouched());
        { // One after the other, each with the edit of its moment. A failure does not stop the rest.
            auto* halt = window->findChild<QQuickItem*>(QStringLiteral("stopExport"));
            CHECK(halt && !halt->isVisible());
            files->fullFor = L"bad.wav";
            CHECK(exporter->start(url("first.wav"), 0, 1, 0, 30) && exporter->start(url("bad.wav"), 0, 1, 0, 10) && exporter->waiting() == 1);
            CHECK(!exporter->start(url("BAD.wav"), 0, 1, 0, 10) && !exporter->start(url("out.avi")) && exporter->waiting() == 1);
            const ClipId loudOne = clips(editor, 2)[0].id;
            Levels silent;
            silent.volume = Rational{0};
            const auto beforeEdit = clips(editor, 2)[0].levels;
            CHECK(exporter->start(url("second.wav"), 0, 1, 0, 30) && editor.apply(PlaceClip{loudOne, {}, silent}) && exporter->start(url("third.wav"), 0, 1, 0, 30));
            CHECK(exporter->waiting() == 3 && editor.undo() && clips(editor, 2)[0].levels == beforeEdit);
            CHECK(halt->isVisible());
            finish();
            files->fullFor.clear();
            CHECK(exporter->waiting() == 0 && !exporter->succeeded() && exporter->message().contains(QStringLiteral("3 of 4")) && exporter->message().contains(QStringLiteral("bad.wav")));
            CHECK(bytes("first.wav") == bytes("second.wav") && bytes("third.wav").size() == bytes("first.wav").size() && bytes("third.wav") != bytes("first.wav"));
            CHECK(!QFile::exists(place.filePath(QStringLiteral("bad.wav"))));
            // Stopping forgets the others.
            CHECK(exporter->start(url("out.mkv")) && exporter->start(url("later.wav")));
            exporter->cancel();
            CHECK(!exporter->running() && !halt->isVisible() && exporter->waiting() == 0 && exporter->message().contains(QStringLiteral("1 waiting")));
            wait([&] { return !partial("out.mkv"); });
            QTest::qWait(100);
            CHECK(untouched() && !QFile::exists(place.filePath(QStringLiteral("later.wav"))));
        }
        CHECK(exporter->start(url("out.mkv")));
        wait([&] { return partial("out.mkv"); });
        exporter->cancel();
        CHECK(!exporter->running() && exporter->message().contains(QStringLiteral("stopped")));
        wait([&] { return !partial("out.mkv"); });
        QTest::qWait(100);
        CHECK(untouched() && !exporter->running() && exporter->message().contains(QStringLiteral("stopped")));
        CHECK(QFile::rename(place.filePath(QStringLiteral("noise.wav")), place.filePath(QStringLiteral("away.wav"))));
        CHECK(exporter->start(url("out.mkv")));
        finish();
        CHECK(!exporter->succeeded() && exporter->message().contains(QStringLiteral("noise.wav")) && untouched());
        CHECK(QFile::rename(place.filePath(QStringLiteral("away.wav")), place.filePath(QStringLiteral("noise.wav"))));
        CHECK(editor.openProject(url("broken")) && exporter->start(url("out.mkv")));
        finish();
        CHECK(!exporter->succeeded() && exporter->message().contains(QStringLiteral("crash.mkv")) && untouched());
        { // A shape that was chosen before the first import stays.
            CHECK(place.mkdir(QStringLiteral("chosen")) && editor.createProject(url("chosen")) && editor.shapes().size() == 4 && editor.shape() == 0 && editor.setShape(1));
            CHECK(editor.importMedia({url("picture.mkv")}));
            wait([&] { return !editor.importing(); });
            CHECK(editor.sequence()->width == 1080 && editor.sequence()->height == 1920 && editor.sequence()->rate == Rational(30000, 1001) && editor.shape() == 1 && !clips(editor, 0).empty());
        }
        CHECK(place.mkdir(QStringLiteral("nothing")) && editor.createProject(url("nothing")) && !exporter->start(url("out.mkv")));
    }

    // The sound is drawn in its clips. Twelve seconds: silence, loud from 2 to 4 on
    // the right only, one loud sample just before 10 and a quiet one at the end.
    {
        AudioFixture steps;
        steps.samples.resize(2 * 12 * 48000);
        for (std::size_t i = 2 * 48000; i < 4 * 48000; ++i) steps.samples[2 * i + 1] = i % 100 < 50 ? .25f : -.25f;
        steps.samples[2 * 479999] = -1;
        steps.samples.back() = .04f;
        write(file("steps.wav"), steps);
        Waveforms waveforms;
        const auto shape = waveforms.of({file("steps.wav"), 0});
        const auto missing = waveforms.of({file("missing.wav"), 0});
        CHECK(waveforms.of({file("steps.wav"), 0}) == shape && !waveforms.settled());
        wait([&] { return waveforms.settled(); });
        const auto is = [&](int hundredth, double level) {
            return std::abs(shape->peak((hundredth + .25) / 100, (hundredth + .75) / 100) - level) < .005;
        };
        CHECK(is(0, 0) && is(199, 0) && is(200, .5) && is(399, .5) && is(400, 0));
        CHECK(is(998, 0) && is(999, 1) && is(1000, 0) && is(1198, 0) && is(1199, .2) && is(1200, 0) && is(-1, 0));
        CHECK(shape->peak(5, 11) == 1 && shape->peak(-1e12, 1) == 0 && shape->peak(12, 1e12) == 0);
        CHECK(missing->peak(0, 100) == 0);
        // The loudness is kept for each side and each tenth.
        CHECK(shape->firstTenth == 0 && shape->tenths.size() == 120 && shape->tenths[25].first < 1e-9 && shape->tenths[25].second > .01 && shape->tenths[15].second < 1e-9);

        keepsShapes(file("steps.wav"), file("stored"), *shape);

        // Silences of the same sound, with a text that is linked to it.
        {
            Session talking = *Session::create({25}, 48000);
            const AssetId any = *talking.addAsset({Rational{-100}, Rational{100}});
            const AssetId voice = *talking.addAsset({Rational{0}, Rational{12}, file("steps.wav").generic_string(), 0});
            const LinkId link = talking.newLink();
            Clip words{{}, link, any, {0, 300}, Rational{0}, Rational{1}, false};
            words.text.content = "a";
            CHECK(talking.apply(talking.revision(), std::vector<InsertClip>{{talking.addTrack(TrackKind::Video), words},
                                                                            {talking.addTrack(TrackKind::Audio), {{}, link, voice, {0, 300}, Rational{0}, Rational{1}, false}}}));
            CHECK(place.mkdir(QStringLiteral("talking")) && ProjectStore::create(files, file("talking"), talking));
            CHECK(editor.openProject(url("talking")));
            const QSize small = window->size();
            window->resize(1100, 740);
            QTest::qWait(100);
            auto* dialog = window->findChild<QObject*>(QStringLiteral("silenceOptions"));
            auto* cut = window->findChild<QQuickItem*>(QStringLiteral("cutSilences"));
            CHECK(dialog && cut && timeline->findSilences(-35, .5, .1).contains(QStringLiteral("problem")));
            timeline->goTo(280);
            QTest::mouseClick(window, Qt::LeftButton, {}, at(20, 0)); // the picture, not the sound itself
            CHECK(QMetaObject::invokeMethod(dialog, "open"));
            wait([&] { return cut->isEnabled(); }); // once the sound is read
            const auto found = [&] { return dialog->property("found").value<QJSValue>().toVariant().toMap(); };
            CHECK(found()[QStringLiteral("count")] == 3 && std::abs(found()[QStringLiteral("seconds")].toDouble() - 233 / 25.) < 1e-9);
            const QImage red = save("window-silences.png");
            const auto isRed = [&](int frame, std::size_t track) { return red.pixelColor((at(frame, track) - QPoint(0, 8)) * red.devicePixelRatio()) == QColor(0x8a, 0x3b, 0x3b); };
            for (const std::size_t track : {0u, 1u})
                CHECK(isRed(2, track) && isRed(45, track) && !isRed(49, track) && !isRed(101, track) && isRed(105, track) && !isRed(249, track) && isRed(255, track) && !isRed(298, track));
            CHECK(QMetaObject::invokeMethod(cut, "clicked"));
            wait([&] { return !dialog->property("visible").toBool(); });
            for (const std::size_t track : {0u, 1u}) {
                const auto& left = clips(editor, track);
                CHECK(left.size() == 3 && left[0].frames == (Range{0, 56}) && left[1].frames == (Range{56, 63}) && left[2].frames == (Range{63, 67}));
                CHECK(left[0].sourceIn == Rational(47, 25) && left[1].sourceIn == Rational(246, 25) && left[2].sourceIn == Rational(296, 25));
            }
            CHECK(editor.undo() && !editor.canUndo() && clips(editor, 1).size() == 1);
            QTest::mouseClick(window, Qt::LeftButton, {}, at(20, 0));
            // A higher limit reaches the end of the clip, where no margin is needed.
            CHECK(timeline->findSilences(-20, .5, .1)[QStringLiteral("seconds")].toDouble() == 237 / 25.);
            CHECK(timeline->findSilences(-35, 4, .1)[QStringLiteral("count")] == 1 && timeline->findSilences(-35, 7, 0)[QStringLiteral("count")] == 0);
            // The volume of the clip counts.
            const ClipId talker = clips(editor, 1)[0].id;
            CHECK(editor.apply(PlaceClip{talker, {}, Levels{Rational(1, 100), 0, 0}}) && timeline->findSilences(-35, .5, .1).contains(QStringLiteral("problem")));
            window->resize(small);
            QTest::qWait(100);
        }

        // Loudness: a recording in two parts, the second one 10 dB louder and cut in two.
        // Its left side is alone, so the balance counts.
        {
            AudioFixture tone;
            tone.samples.resize(2 * 10 * 48000);
            for (std::size_t i = 0; i < 10 * 48000; ++i)
                for (std::size_t c = 0; c < 2; ++c)
                    tone.samples[2 * i + c] = static_cast<float>((i < 5 * 48000 ? .01 : .0316228) * std::sin(2 * std::numbers::pi * 1000 * static_cast<double>(i) / 48000));
            write(file("tone.wav"), tone);
            Session loud = *Session::create({25}, 48000);
            const AssetId take = *loud.addAsset({Rational{0}, Rational{10}, file("tone.wav").generic_string(), 0});
            const AssetId other = *loud.addAsset({Rational{0}, Rational{12}, file("steps.wav").generic_string(), 0});
            const TrackId line = loud.addTrack(TrackKind::Audio);
            const Rational one{1};
            CHECK(loud.apply(loud.revision(), std::vector<InsertClip>{{line, {{}, {}, take, {0, 125}, Rational{0}, one, false}},
                                                                      {line, {{}, {}, take, {125, 200}, Rational{5}, one, false}},
                                                                      {line, {{}, {}, take, {200, 250}, Rational{8}, one, false, {}, Levels{Rational(1, 2)}}},
                                                                      {line, {{}, {}, other, {300, 350}, Rational{0}, one, false}}}));
            CHECK(place.mkdir(QStringLiteral("loud")) && ProjectStore::create(files, file("loud"), loud));
            const auto field = [&](const char* name) { return named(window->contentItem(), QLatin1String(name)); };
            const auto lufs = [&] { return timeline->levels()[QStringLiteral("loudness")].toDouble(); };
            CHECK(editor.openProject(url("loud")));
            timeline->goTo(349);
            QTest::mouseClick(window, Qt::LeftButton, {}, at(20, 0));
            tab("sound");
            CHECK(field("loudness")->isVisible());
            // The field follows when the file is read. The quiet half counts too, because
            // it is not 10 below the mean: -40 and -30 together are -32.6.
            wait([&] { return field("setLoudness")->isEnabled(); });
            CHECK(std::abs(lufs() + 32.6) < .1);
            { // A volume that changes from one point to the next.
                const auto press = [&](const char* name) { CHECK(QMetaObject::invokeMethod(field(name), "click")); };
                const auto points = [&] { return clips(editor, 0)[0].levels.line.size(); };
                const auto height = [&](const QImage& saved, std::int64_t frame) {
                    const QPointF middle = timeline->mapToScene(timeline->position(frame, 0));
                    int tall = 0;
                    for (int y = 0; y < 16; ++y)
                        if (saved.pixelColor(((middle + QPointF(0, y)) * saved.devicePixelRatio()).toPoint()) == QColor(0x4f, 0xb3, 0xa6)) tall = y;
                    return tall;
                };
                timeline->setLevel(QStringLiteral("volume"), 1000);
                const Range all = clips(editor, 0)[0].frames;
                const std::int64_t early = all.start + 10, late = all.end - 10, half = (early + late) / 2;
                CHECK(!field("here")->isVisible() && !field("removePoint")->isVisible() && !field("moving")->isVisible());
                timeline->goTo(late);
                press("varying");
                CHECK(points() == 1 && field("varying")->property("checked").toBool() && field("here")->isVisible() && field("here")->property("value").toInt() == 1000);
                const int tallest = height(save("window-volume-flat.png"), early);
                timeline->goTo(early);
                CHECK(!field("removePoint")->isEnabled());
                timeline->setLevel(QStringLiteral("here"), 0);
                CHECK(points() == 2 && field("here")->property("value").toInt() == 0 && field("removePoint")->isEnabled() && clips(editor, 0)[0].levels.volume == Rational{10});
                timeline->goTo(half);
                CHECK(std::abs(field("here")->property("value").toInt() - 500) <= 5);
                const QImage lined = save("window-volume.png");
                std::printf("Volume: heights %d, %d, %d of %d\n", height(lined, early + 3), height(lined, half + 3), height(lined, late - 3), tallest);
                CHECK(height(lined, early + 3) < height(lined, half + 3) && height(lined, half + 3) < height(lined, late - 3) && height(lined, late - 3) <= tallest);
                // Points move with the mouse, up to the next one. A click on one goes to it.
                const auto frameOfPoint = [&](std::size_t i) { return frameOf(*editor.sequence(), clips(editor, 0)[0], clips(editor, 0)[0].levels.line[i].at); };
                const auto dragPoint = [&](std::int64_t grab, std::int64_t end) {
                    const QPoint low(0, 13), a = at(grab, 0) + low, b = at(end, 0) + low;
                    QTest::mousePress(window, Qt::LeftButton, {}, a);
                    for (int i = 1; i <= 10; ++i) QTest::mouseMove(window, a + (b - a) * i / 10);
                    QTest::mouseRelease(window, Qt::LeftButton, {}, b);
                };
                QTest::mouseClick(window, Qt::LeftButton, {}, at(early, 0) + QPoint(4, 13));
                CHECK(timeline->playhead() == early && points() == 2);
                timeline->goTo(half);
                dragPoint(early, early + 40);
                CHECK(std::abs(frameOfPoint(0) - early - 40) <= 1 && frameOfPoint(1) == late && timeline->playhead() == half && clips(editor, 0)[0].frames == all);
                CHECK(clips(editor, 0)[0].levels.line[0].volume == Rational{0} && editor.undo() && frameOfPoint(0) == early);
                dragPoint(early, all.end + 40);
                CHECK(frameOfPoint(0) == late - 1 && editor.undo());
                dragPoint(late, all.end + 40);
                CHECK(frameOfPoint(1) == all.end - 1 && editor.undo());
                // Backwards, the points are heard in the other order.
                CHECK(editor.apply(SpeedClip{clips(editor, 0)[0].id, Rational{1}, true}));
                const std::int64_t heard0 = frameOfPoint(0), heard1 = frameOfPoint(1);
                CHECK(heard1 < heard0);
                dragPoint(heard0, heard0 - 40);
                CHECK(std::abs(frameOfPoint(0) - heard0 + 40) <= 1 && frameOfPoint(1) == heard1 && editor.undo());
                dragPoint(heard0, heard1 - 5);
                CHECK(frameOfPoint(0) == heard1 + 1 && editor.undo() && editor.undo());
                press("pointBefore");
                CHECK(timeline->playhead() == early);
                press("removePoint");
                CHECK(points() == 1 && field("here")->property("value").toInt() == 1000);
                timeline->goTo(all.end + 5); // another field keeps the points, and this one needs its clip
                const auto stays = digest(*editor.sequence());
                timeline->setLevel(QStringLiteral("here"), 50);
                CHECK(digest(*editor.sequence()) == stays && !editor.message().isEmpty() && !field("varying")->isEnabled());
                timeline->setLevel(QStringLiteral("volume"), 100);
                CHECK(points() == 1);
                timeline->goTo(half);
                press("varying");
                CHECK(points() == 0 && !field("here")->isVisible());
                while (editor.canUndo()) CHECK(editor.undo());
                timeline->goTo(349);
            }
            CHECK(QMetaObject::invokeMethod(field("setLoudness"), "click") && std::abs(lufs() + 14) < .05 && editor.canUndo());
            const Rational raised = clips(editor, 0)[0].levels.volume;
            CHECK(raised > Rational{8} && clips(editor, 0)[1].levels.volume == raised && clips(editor, 0)[2].levels.volume == raised);
            CHECK(clips(editor, 0)[3].levels.volume == one && editor.undo() && !editor.canUndo() && clips(editor, 0)[2].levels.volume == Rational(1, 2));
            // An even level brings both halves to that mean, in all parts of the recording. A
            // later change keeps the loudness that was measured first.
            const auto evened = [&](const Rational& share) {
                const auto parts = clips(editor, 0);
                return std::ranges::all_of(parts.begin(), parts.begin() + 3, [&](const Clip& c) { return c.levels.even == share && std::abs(static_cast<double>(c.levels.usual.num()) / static_cast<double>(c.levels.usual.den()) + 32.6) < .15; }) &&
                       parts[3].levels.even == Rational{0};
            };
            timeline->setLevel(QStringLiteral("even"), 100);
            CHECK(evened(one) && field("even")->property("value") == 1000 && std::abs(lufs() + 32.6) < .3);
            save("window-even.png");
            const Rational usual = clips(editor, 0)[0].levels.usual;
            CHECK(editor.apply(RemoveClip{clips(editor, 0)[1].id, false, {clips(editor, 0)[2].id}})); // the loud half
            timeline->setLevel(QStringLiteral("even"), 50);
            CHECK(clips(editor, 0)[0].levels.even == Rational(1, 2) && clips(editor, 0)[0].levels.usual == usual && lufs() < -35);
            timeline->setLevel(QStringLiteral("even"), 80);
            CHECK(clips(editor, 0)[0].levels.even == Rational(4, 5) && clips(editor, 0)[0].levels.usual == usual);
            CHECK(editor.undo() && editor.undo() && editor.undo() && editor.undo());
            timeline->setLevel(QStringLiteral("even"), 0);
            CHECK(!editor.canUndo() && clips(editor, 0)[0].levels == Levels{});
            // What is exported has that loudness.
            timeline->setLoudness(-23);
            save("window-loudness.png");
            CHECK(exporter->start(url("loud.mkv"), 0, 1, 0, 250));
            wait([&] { return !exporter->running(); });
            const auto told = [&] {
                const auto found = QRegularExpression(QStringLiteral("Loudness: (-[0-9]+[.,][0-9]) LUFS")).match(exporter->message());
                return found.hasMatch() ? found.captured(1).replace(QLatin1Char(','), QLatin1Char('.')).toDouble() : 0;
            };
            CHECK(exporter->succeeded() && std::abs(told() + 23) < .15);
            CHECK(exporter->start(url("loud.wav"), 0, 1, 0, 250));
            wait([&] { return !exporter->running(); });
            CHECK(exporter->succeeded() && std::abs(told() + 23) < .15);
            // Or a loudness that is chosen for the file, higher or lower. The edit stays.
            for (const char* name : {"chosen.wav", "chosen.mkv"})
                for (const double target : {-30., -20.}) {
                    CHECK(exporter->start(url(name), 0, 1, 0, 250, target));
                    wait([&] { return !exporter->running(); });
                    CHECK(exporter->succeeded() && std::abs(told() - target) < .06 && !exporter->message().contains(QStringLiteral("because")));
                }
            CHECK(!exporter->start(url("chosen.wav"), 0, 1, 0, 250, -41) && !exporter->start(url("chosen.wav"), 0, 1, 0, 250, 3));
            // Not more than 40 dB louder, and the message says so. This is about -63 LUFS.
            std::vector<ClipId> all;
            for (const Clip& c : clips(editor, 0)) all.push_back(c.id);
            CHECK(editor.apply(SetVolume{all, clips(editor, 0)[0].levels.volume / Rational{100}}));
            CHECK(exporter->start(url("chosen.wav"), 0, 1, 0, 250, -14));
            wait([&] { return !exporter->running(); });
            std::printf("Raised by 40 dB at most: %.1f LUFS\n", told());
            CHECK(exporter->succeeded() && std::abs(told() + 23) < .15 && exporter->message().endsWith(QStringLiteral("too quiet for -14")) && editor.undo());
            CHECK(editor.apply(SetVolume{{clips(editor, 0)[0].id}, Rational{0}}) && !timeline->levels().contains(QStringLiteral("loudness")));
            // Too quiet for the target: the limit, and it says so.
            timeline->setLoudness(0);
            CHECK(clips(editor, 0)[0].levels.volume == Rational{10} && editor.message().contains(QStringLiteral("limit")));
            CHECK(place.mkdir(QStringLiteral("loud-heard")) && editor.createProject(url("loud-heard")) && editor.importMedia({url("loud.mkv")}));
            wait([&] { return !editor.importing(); });
            QTest::mouseClick(window, Qt::LeftButton, {}, at(20, editor.sequence()->tracks.size() - 1));
            wait([&] { return timeline->levels().contains(QStringLiteral("loudness")); });
            CHECK(std::abs(lufs() + 23) < .1);
            // One side alone is 3 dB less.
            CHECK(editor.apply(PlaceClip{timeline->selected(), {}, Levels{one, 0, 0, 0, Rational{-1}}}) && std::abs(lufs() + 26) < .1);
        }

        Session spoken = *Session::create({25}, 48000);
        const AssetId talk = *spoken.addAsset({Rational{0}, Rational{12}, file("steps.wav").generic_string(), 0});
        const TrackId voice = spoken.addTrack(TrackKind::Audio);
        CHECK(spoken.apply(spoken.revision(), std::vector<InsertClip>{
            {voice, {{}, {}, talk, {0, 100}, Rational{0}, Rational{1}, false}},
            {voice, {{}, {}, talk, {100, 200}, Rational{0}, Rational{1}, true}},
            {voice, {{}, {}, talk, {200, 250}, Rational{0}, Rational{2}, false}},
            {voice, {{}, {}, talk, {250, 300}, Rational{2}, Rational{1}, false, {}, Levels{Rational{0}, 0, 0}}}}));
        CHECK(place.mkdir(QStringLiteral("spoken")) && ProjectStore::create(files, file("spoken"), spoken));
        CHECK(editor.openProject(url("spoken")));
        timeline->goTo(299);
        wait([&] { return timeline->waveforms().settled(); });
        const auto drawn = [&](std::int64_t frame, int above = -3) { // the name is above
            const QImage shown = window->grabWindow();
            return shown.pixelColor((at(frame, 0) - QPoint(0, above)) * shown.devicePixelRatio()) == QColor(0x4f, 0xb3, 0xa6);
        };
        save("window-waveform.png");
        for (const int frame : {10, 45, 155, 190, 210, 220, 260, 290}) CHECK(!drawn(frame));
        for (const int frame : {55, 95, 105, 145, 230, 245}) CHECK(drawn(frame) && drawn(frame, -6) && !drawn(frame, 10));
        // A cut keeps the sound in place, and so does a drag of the edge until its release.
        CHECK(editor.apply(TrimHead{clips(editor, 0)[0].id, 30}) && !drawn(45) && drawn(55) && editor.undo());
        const QPoint edge = at(0, 0) + QPoint(2, 12);
        const auto pixels = [&](int frames) { return QPoint(static_cast<int>(frames * timeline->zoom()), 0); };
        QTest::mousePress(window, Qt::LeftButton, {}, edge);
        QTest::mouseMove(window, edge + pixels(15));
        QTest::mouseMove(window, edge + pixels(30));
        CHECK(!drawn(45) && drawn(55) && drawn(95));
        QTest::mouseRelease(window, Qt::LeftButton, {}, edge + pixels(30));
        CHECK(!drawn(45) && drawn(55) && clips(editor, 0)[0].frames.start > 25 && editor.undo());
        CHECK(!editor.canUndo());
    }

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
    window->resize(1100, 700);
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
    if (!editor.createSample(QUrl::fromLocalFile(fourth.path()))) std::fprintf(stderr, "%s\n", qPrintable(editor.message()));
    CHECK(clips(editor, 0).size() == 40);
    // A first edit without the mouse.
    {
        Session bare = *Session::create({25}, 48000);
        const AssetId any = *bare.addAsset({Rational{0}, Rational{12}});
        const TrackId low = bare.addTrack(TrackKind::Video);
        bare.addTrack(TrackKind::Video);
        const TrackId voices = bare.addTrack(TrackKind::Audio);
        const Rational one{1};
        std::vector<InsertClip> parts;
        for (std::int64_t i = 0; i < 2; ++i) {
            const LinkId link = bare.newLink();
            for (const TrackId line : {low, voices}) parts.push_back({line, {{}, link, any, {i * 100, i * 100 + 100}, Rational{4 * i}, one, false}});
        }
        parts.push_back({voices, {{}, {}, any, {250, 300}, Rational{0}, one, false}});
        CHECK(bare.apply(bare.revision(), parts));
        CHECK(place.mkdir(QStringLiteral("bare")) && ProjectStore::create(files, file("bare"), bare));
        CHECK(editor.openProject(url("bare")));
        timeline->forceActiveFocus();
        const auto key = [&](Qt::Key k, Qt::KeyboardModifiers with = {}) { QTest::keyClick(window, k, with); };
        const auto clip = [&](std::size_t track, std::size_t n) { return clips(editor, track)[n]; };
        const auto frames = [&](std::size_t track) {
            std::vector<Range> all;
            for (const Clip& c : clips(editor, track)) all.push_back(c.frames);
            return all;
        };
        using Ranges = std::vector<Range>;

        // Places: every edge, both ends and the whole edit in view.
        key(Qt::Key_End);
        CHECK(timeline->playhead() == 300);
        for (const std::int64_t edge : {250, 200, 100, 0, 0}) {
            key(Qt::Key_PageUp);
            CHECK(timeline->playhead() == edge);
        }
        key(Qt::Key_Z);
        CHECK(timeline->origin() == 0 && std::abs(300 * timeline->zoom() - timeline->width() * .98) < .01);
        key(Qt::Key_PageDown);
        const qreal shown = timeline->position(100, 0).x();
        key(Qt::Key_Plus, Qt::ShiftModifier);
        CHECK(timeline->zoom() > 300 / timeline->width() && std::abs(timeline->position(100, 0).x() - shown) < .01);
        key(Qt::Key_Home);
        CHECK(timeline->playhead() == 0);

        // Selection: line by line, over the empty track on top, and again after a jump.
        key(Qt::Key_Down);
        CHECK(timeline->selected() == clip(0, 0).id);
        key(Qt::Key_Up);
        CHECK(timeline->selected() == clip(0, 0).id);
        key(Qt::Key_Down);
        CHECK(timeline->selected() == clip(2, 0).id);
        key(Qt::Key_PageDown);
        key(Qt::Key_Up);
        CHECK(timeline->selected() == clip(2, 1).id); // the same line first
        key(Qt::Key_Up);
        CHECK(timeline->selected() == clip(0, 1).id);

        // Trim both ends to the playhead. The linked sound follows, and its neighbor
        // is the limit also before the first edit.
        key(Qt::Key_End);
        key(Qt::Key_W);
        CHECK(frames(0) == (Ranges{{0, 100}, {100, 250}}) && editor.undo());
        timeline->goTo(100);
        for (int i = 0; i < 3; ++i) key(Qt::Key_Right, Qt::ShiftModifier);
        key(Qt::Key_Q);
        CHECK(frames(0) == (Ranges{{0, 100}, {130, 200}}) && frames(2) == (Ranges{{0, 100}, {130, 200}, {250, 300}}) && clip(0, 1).sourceIn == Rational(26, 5));
        for (int i = 0; i < 5; ++i) key(Qt::Key_Right, Qt::ShiftModifier);
        key(Qt::Key_W);
        CHECK(frames(0) == (Ranges{{0, 100}, {130, 180}}) && frames(2) == (Ranges{{0, 100}, {130, 180}, {250, 300}}));
        // On the wrong side nothing changes, and a file is not longer than it is.
        key(Qt::Key_Q);
        CHECK(frames(0) == (Ranges{{0, 100}, {130, 180}}) && editor.message().contains(QStringLiteral("other side")));
        key(Qt::Key_End);
        key(Qt::Key_W);
        CHECK(frames(0) == (Ranges{{0, 100}, {130, 250}}) && editor.undo()); // the next sound is there

        // Move it, by frames and to the other picture track.
        key(Qt::Key_Left, Qt::AltModifier);
        key(Qt::Key_Left, Qt::AltModifier | Qt::ShiftModifier);
        CHECK(frames(0) == (Ranges{{0, 100}, {119, 169}}) && clip(2, 1).frames == (Range{119, 169}));
        key(Qt::Key_Up, Qt::AltModifier);
        CHECK(frames(0) == (Ranges{{0, 100}}) && frames(1) == (Ranges{{119, 169}}) && clip(2, 1).frames == (Range{119, 169}));
        key(Qt::Key_Up, Qt::AltModifier); // there is no track above
        key(Qt::Key_Down, Qt::AltModifier);
        CHECK(frames(1).empty() && frames(0).size() == 2);
        key(Qt::Key_Down, Qt::AltModifier); // pictures do not go to a sound track
        CHECK(frames(0).size() == 2 && frames(2).size() == 3);

        // The gap between them is reached and closed.
        key(Qt::Key_Home);
        key(Qt::Key_PageDown);
        key(Qt::Key_Down);
        CHECK(timeline->gapSelected() && !timeline->selected());
        key(Qt::Key_Delete);
        CHECK(clip(0, 1).frames == (Range{100, 150}));
        key(Qt::Key_Up);

        // The menu by key. Its first entry splits.
        auto* menu = window->findChild<QObject*>(QStringLiteral("actions"));
        key(Qt::Key_Home);
        key(Qt::Key_Down);
        for (int i = 0; i < 4; ++i) key(Qt::Key_Right, Qt::ShiftModifier);
        const std::size_t count = frames(0).size();
        key(Qt::Key_F10, Qt::ShiftModifier);
        wait([&] { return menu->property("opened").toBool(); });
        save("window-menu.png");
        key(Qt::Key_Down);
        key(Qt::Key_Return);
        wait([&] { return !menu->property("visible").toBool(); });
        CHECK(frames(0).size() == count + 1 && clip(0, 0).frames == (Range{0, 40}));
        // And by the right button, which selects and moves the playhead first.
        QTest::mouseClick(window, Qt::RightButton, {}, at(20, 0) + QPoint(1, 0)); // a frame is 3 pixels wide here
        wait([&] { return menu->property("opened").toBool(); });
        CHECK(timeline->playhead() == 20 && timeline->selected() == clip(0, 0).id);
        CHECK(QMetaObject::invokeMethod(window->findChild<QObject*>(QStringLiteral("endHere")), "triggered"));
        CHECK(clip(0, 0).frames == (Range{0, 20}));
        key(Qt::Key_Escape);
        wait([&] { return !menu->property("visible").toBool(); });
        CHECK(timeline->hasActiveFocus());
        // That button does not drag.
        const auto still = frames(0);
        QTest::mousePress(window, Qt::RightButton, {}, at(10, 0));
        for (const int moved : {20, 60}) QTest::mouseMove(window, at(10, 0) + QPoint(moved, 0));
        QTest::mouseRelease(window, Qt::RightButton, {}, at(10, 0) + QPoint(60, 0));
        CHECK(frames(0) == still);
        if (menu->property("visible").toBool()) key(Qt::Key_Escape);
        wait([&] { return !menu->property("visible").toBool(); });
        timeline->goTo(5);
        key(Qt::Key_Down);

        // Enter goes to the values, and Escape comes back.
        key(Qt::Key_Return);
        QQuickItem* field = window->activeFocusItem();
        auto* fields = window->findChild<QQuickItem*>(QStringLiteral("content"))->parentItem()->parentItem()->parentItem();
        CHECK(field && field != timeline && fields->isAncestorOf(field));
        key(Qt::Key_Escape);
        CHECK(timeline->hasActiveFocus());
        // T types at once. The letters are words then, not commands.
        key(Qt::Key_End);
        key(Qt::Key_T);
        for (const char letter : {'q', 'w', 'b'}) QTest::keyClick(window, letter);
        key(Qt::Key_Escape);
        CHECK(timeline->hasActiveFocus() && timeline->text()[QStringLiteral("content")] == QStringLiteral("qwb"));

        auto* list = window->findChild<QObject*>(QStringLiteral("keys"));
        key(Qt::Key_F1);
        wait([&] { return list->property("opened").toBool(); });
        save("window-keys.png");
        key(Qt::Key_Escape);
        wait([&] { return !list->property("visible").toBool(); });
        CHECK(timeline->hasActiveFocus());
    }

    // Several clips at once: three pairs and a sound on a track of its own.
    {
        Session many = *Session::create({25}, 48000);
        const AssetId any = *many.addAsset({Rational{0}, Rational{40}});
        const TrackId top = many.addTrack(TrackKind::Video), sounds = many.addTrack(TrackKind::Audio), extra = many.addTrack(TrackKind::Audio);
        many.addTrack(TrackKind::Video);
        const Rational one{1};
        std::vector<InsertClip> parts{{extra, {{}, {}, any, {0, 30}, Rational{0}, one, false}}};
        for (std::int64_t i = 0; i < 3; ++i) {
            const LinkId link = many.newLink();
            for (const TrackId line : {top, sounds}) parts.push_back({line, {{}, link, any, {i * 50, i * 50 + 50}, Rational{0}, one, false}});
        }
        CHECK(many.apply(many.revision(), parts));
        CHECK(place.mkdir(QStringLiteral("many")) && ProjectStore::create(files, file("many"), many));
        CHECK(editor.openProject(url("many")));
        timeline->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Z);
        const auto frames = [&](std::size_t track) {
            std::vector<Range> all;
            for (const Clip& c : clips(editor, track)) all.push_back(c.frames);
            return all;
        };
        using Ranges = std::vector<Range>;
        const Ranges begin{{0, 50}, {50, 100}, {100, 150}};
        const auto much = [&] { return timeline->selection()[QStringLiteral("count")].toInt(); };
        const auto can = [&](const char* what) { return timeline->selection()[QLatin1String(what)].toBool(); };
        const auto click = [&](std::int64_t frame, std::size_t track, Qt::KeyboardModifiers with = {}) { QTest::mouseClick(window, Qt::LeftButton, with, at(frame, track)); };
        const auto drag = [&](std::int64_t frame, std::size_t track, std::int64_t by, int down = 0) {
            const QPoint low = at(frame, track) + QPoint(3, 0), high = at(frame + by, track) + QPoint(3, down); // inside the frame
            QTest::mousePress(window, Qt::LeftButton, {}, low);
            QTest::mouseMove(window, (low + high) / 2);
            QTest::mouseMove(window, high, 20);
            QTest::mouseRelease(window, Qt::LeftButton, {}, high);
        };
        click(75, 0);
        CHECK(much() == 2 && can("linked") && !can("linkable") && !can("several"));
        click(120, 1, Qt::ControlModifier); // the sound stands for its picture
        CHECK(much() == 4 && can("several") && timeline->selected() == clips(editor, 1)[2].id);
        save("window-several.png");
        // One drag moves them all, also by the one that was picked first.
        drag(75, 0, 40);
        const std::int64_t by = frames(0)[1].start - 50;
        CHECK(by > 30 && frames(0) == (Ranges{{0, 50}, {50 + by, 100 + by}, {100 + by, 150 + by}}) && frames(1) == frames(0) && much() == 4);
        CHECK(editor.undo() && frames(0) == begin && !editor.canUndo());
        // An edge belongs to one clip, and its links.
        drag(149, 0, -20);
        CHECK(frames(0)[1] == begin[1] && frames(0)[2].end < 140 && frames(1) == frames(0) && editor.undo());
        drag(149, 0, 20); // the other one has no room at its end, which does not matter
        CHECK(frames(0)[1] == begin[1] && frames(0)[2].end > 160 && frames(1) == frames(0) && editor.undo());
        // They stay on their tracks, and a click without a drag selects one again.
        drag(75, 0, 0, -static_cast<int>(timeline->rowHeight()));
        CHECK(frames(0) == begin && clips(editor, 3).empty());
        click(75, 0);
        CHECK(much() == 2 && !can("several"));
        // Taking one away again, the last one and the first one.
        click(20, 0, Qt::ControlModifier);
        click(120, 0, Qt::ControlModifier);
        CHECK(much() == 6);
        click(120, 1, Qt::ControlModifier);
        CHECK(much() == 4 && timeline->selected() != clips(editor, 0)[2].id);
        click(20, 0, Qt::ControlModifier);
        CHECK(much() == 2 && timeline->selected() == clips(editor, 0)[1].id);
        // By key: with Shift line by line, everything, and what comes later.
        timeline->goTo(10);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Down);
        QTest::keyClick(window, Qt::Key_Down, Qt::ShiftModifier);
        CHECK(much() == 3 && can("linkable"));
        // Link the sound of its own to the pair, move them and separate all three.
        QTest::keyClick(window, Qt::Key_L, Qt::ControlModifier);
        CHECK(clips(editor, 2)[0].link && clips(editor, 2)[0].link == clips(editor, 0)[0].link && clips(editor, 1)[0].link == clips(editor, 0)[0].link && !can("linkable"));
        QTest::keyClick(window, Qt::Key_U, Qt::ControlModifier);
        for (const std::size_t track : {0u, 1u, 2u}) CHECK(!clips(editor, track)[0].link);
        CHECK(editor.undo() && editor.undo() && frames(0) == begin && clips(editor, 0)[0].link && !clips(editor, 2)[0].link);
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier);
        CHECK(much() == 7);
        timeline->goTo(50);
        QTest::keyClick(window, Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
        CHECK(much() == 4);
        QTest::keyClick(window, Qt::Key_Right, Qt::AltModifier);
        CHECK(frames(1) == (Ranges{{0, 50}, {51, 101}, {101, 151}}) && editor.undo());
        // Delete the first and the last pair, and close.
        click(20, 0);
        click(120, 0, Qt::ControlModifier);
        QTest::keyClick(window, Qt::Key_Delete, Qt::ShiftModifier);
        CHECK(frames(0) == (Ranges{{0, 50}}) && frames(1) == frames(0) && frames(2) == (Ranges{{0, 30}}) && much() == 0);
        CHECK(editor.undo() && frames(0) == begin && !editor.canUndo());
        // The right button keeps several clips selected if it hits one of them.
        click(20, 0);
        click(120, 0, Qt::ControlModifier);
        auto* menu = window->findChild<QObject*>(QStringLiteral("actions"));
        QTest::mouseClick(window, Qt::RightButton, {}, at(20, 0));
        wait([&] { return menu->property("opened").toBool(); });
        CHECK(much() == 4 && window->findChild<QObject*>(QStringLiteral("unlink"))->property("enabled").toBool() && !window->findChild<QObject*>(QStringLiteral("link"))->property("enabled").toBool());
        CHECK(QMetaObject::invokeMethod(window->findChild<QObject*>(QStringLiteral("unlink")), "triggered"));
        CHECK(!clips(editor, 0)[0].link && !clips(editor, 1)[2].link && clips(editor, 0)[1].link);
        QTest::keyClick(window, Qt::Key_Escape);
        wait([&] { return !menu->property("visible").toBool(); });
    }

    // A time that is typed. The rate is not a whole number.
    {
        Session paced = *Session::create({Rational(30000, 1001)}, 48000);
        const AssetId any = *paced.addAsset({Rational{0}, Rational{8000}});
        CHECK(paced.apply(paced.revision(), std::vector<InsertClip>{{paced.addTrack(TrackKind::Video), {{}, {}, any, {0, 200000}, Rational{0}, Rational{1}, false}}}));
        CHECK(place.mkdir(QStringLiteral("paced")) && ProjectStore::create(files, file("paced"), paced));
        CHECK(editor.openProject(url("paced")));
        timeline->forceActiveFocus();
        auto* shown = window->findChild<QQuickItem*>(QStringLiteral("time"));
        auto* wanted = window->findChild<QQuickItem*>(QStringLiteral("wantedTime"));
        for (const auto& [typed, frame] : std::initializer_list<std::pair<const char*, std::int64_t>>{
                 {"10", 300}, {"1:15.5", 2263}, {" 1:15,5 ", 2263}, {"1:00:00", 107892}, {"0:00:01.001", 30}, {"120f", 120}, {"+2", 180},
                 {"-1.001", 150}, {"-10F", 140}, {"-99", 0}, {"5000:00", 200000}, {"0", 0}}) {
            CHECK(timeline->goToTime(QString::fromLatin1(typed)));
            CHECK(timeline->playhead() == frame);
        }
        for (const char* typed : {"", "1:2:3:4", "abc", "1.2.3", "--1", "1:", "12x", "1.5f", "1234567890"}) {
            CHECK(timeline->goToTime(QStringLiteral("7f")) && !timeline->goToTime(QString::fromLatin1(typed)));
            CHECK(timeline->playhead() == 7);
        }
        // What is shown leads back to the same frame, also from frame 8,991 at 299.9997 s.
        for (std::int64_t frame = 8991 % 997; frame < 200000; frame += 997) {
            timeline->goTo(frame);
            const QString typed = shown->property("text").toString();
            CHECK(!typed.contains(QStringLiteral(":60")) && timeline->goToTime(typed) && timeline->playhead() == frame);
        }
        timeline->goTo(8991);
        CHECK(shown->property("text").toString() == QStringLiteral("5:00.000"));
        // By key and by click.
        const auto write = [&](const QString& letters) {
            for (const QChar letter : letters) QTest::keyClick(window, letter.toLatin1());
        };
        QTest::keyClick(window, Qt::Key_G);
        CHECK(wanted->isVisible() && wanted->hasActiveFocus());
        write(QStringLiteral("nothing"));
        QTest::keyClick(window, Qt::Key_Return);
        CHECK(wanted->isVisible() && timeline->playhead() != 60);
        write(QStringLiteral("60f"));
        QTest::keyClick(window, Qt::Key_Return);
        CHECK(!wanted->isVisible() && timeline->playhead() == 60 && timeline->hasActiveFocus());
        QTest::mouseClick(window, Qt::LeftButton, {}, shown->mapToScene({30, 14}).toPoint());
        CHECK(wanted->isVisible());
        write(QStringLiteral("90f"));
        QTest::keyClick(window, Qt::Key_Escape);
        CHECK(!wanted->isVisible() && timeline->playhead() == 60 && timeline->hasActiveFocus());
    }

    // Cuts and contents that move while everything else stays.
    {
        Session exact = *Session::create({25}, 48000);
        const AssetId any = *exact.addAsset({Rational{0}, Rational{40}}), brief = *exact.addAsset({Rational{0}, Rational{4}});
        const TrackId top = exact.addTrack(TrackKind::Video), sounds = exact.addTrack(TrackKind::Audio);
        const LinkId left = exact.newLink(), right = exact.newLink();
        const Rational one{1};
        CHECK(exact.apply(exact.revision(), std::vector<InsertClip>{
            {top, {{}, left, any, {0, 50}, Rational{10}, one, false}}, {sounds, {{}, left, any, {0, 50}, Rational{10}, one, false}},
            {top, {{}, right, any, {50, 100}, Rational{20}, one, false}}, {sounds, {{}, right, any, {50, 100}, Rational{20}, one, false}},
            {top, {{}, {}, brief, {100, 150}, Rational{1}, one, true}}}));
        CHECK(place.mkdir(QStringLiteral("exact")) && ProjectStore::create(files, file("exact"), exact));
        CHECK(editor.openProject(url("exact")));
        timeline->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Z);
        const auto frames = [&](std::size_t track) {
            std::vector<Range> all;
            for (const Clip& c : clips(editor, track)) all.push_back(c.frames);
            return all;
        };
        using Ranges = std::vector<Range>;
        const auto source = [&](std::size_t track, std::size_t n) { return clips(editor, track)[n].sourceIn; };
        const Ranges begin{{0, 50}, {50, 100}, {100, 150}};
        const auto drag = [&](std::int64_t frame, std::size_t track, std::int64_t by, Qt::KeyboardModifiers with) {
            const QPoint low = at(frame, track) + QPoint(3, 0), high = at(frame + by, track) + QPoint(3, 0);
            QTest::mousePress(window, Qt::LeftButton, with, low);
            for (const QPoint to : {(low + high) / 2, high}) {
                QMouseEvent move(QEvent::MouseMove, QPointF(to), window->mapToGlobal(QPointF(to)), Qt::NoButton, Qt::LeftButton, with);
                QCoreApplication::sendEvent(window, &move);
            }
            QTest::qWait(20);
        };
        const auto drop = [&](std::int64_t frame, std::size_t track) { QTest::mouseRelease(window, Qt::LeftButton, Qt::AltModifier, at(frame, track)); };
        // The cut between two pairs, from either side. The end of the edit stays.
        const auto rolled = [&](std::int64_t by) {
            return frames(0) == (Ranges{{0, 50 + by}, {50 + by, 100}, {100, 150}}) && frames(1) == (Ranges{{0, 50 + by}, {50 + by, 100}}) &&
                   source(0, 0) == Rational{10} && source(0, 1) == Rational{20} + Rational(by, 25) && source(1, 1) == source(0, 1);
        };
        drag(49, 0, 20, Qt::AltModifier);
        save("window-roll.png");
        drop(69, 0);
        const std::int64_t later = frames(0)[0].end - 50; // whole pixels are not whole frames
        CHECK(later >= 18 && later <= 21 && rolled(later) && editor.undo() && frames(0) == begin && !editor.canUndo());
        drag(50, 1, -20, Qt::AltModifier);
        drop(30, 1);
        const std::int64_t earlier = frames(0)[0].end - 50;
        CHECK(earlier >= -21 && earlier <= -18 && rolled(earlier) && editor.undo());
        // As far as both clips allow: each keeps a frame, and files end.
        drag(49, 0, 90, Qt::AltModifier);
        drop(139, 0);
        CHECK(rolled(49) && editor.undo());
        // The content under a clip that stays.
        drag(75, 0, 20, Qt::AltModifier);
        drop(95, 0);
        CHECK(frames(0) == begin && source(0, 1) <= Rational{20} - Rational(18, 25) && source(0, 1) >= Rational{20} - Rational(21, 25) && source(1, 1) == source(0, 1) && editor.undo());
        // The same drag without Alt moves the clip, or nothing if there is no room.
        drag(75, 0, 20, {});
        drop(95, 0);
        CHECK(source(0, 1) == Rational{20});
        // By key, backwards and up to the end of the file.
        timeline->goTo(120);
        QTest::mouseClick(window, Qt::LeftButton, {}, at(120, 0));
        QTest::keyClick(window, Qt::Key_C);
        CHECK(source(0, 2) == Rational(24, 25) && editor.undo());
        for (int i = 0; i < 4; ++i) QTest::keyClick(window, Qt::Key_X, Qt::ShiftModifier);
        CHECK(source(0, 2) == Rational{2} && frames(0) == begin);
        CHECK(editor.message() == QStringLiteral("The file has nothing more on this side"));
        while (editor.canUndo()) CHECK(editor.undo());
        // The nearest cut of the selected clip.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(80, 0));
        timeline->goTo(60);
        QTest::keyClick(window, Qt::Key_E);
        CHECK(rolled(10) && editor.undo());
        // A pair cannot lose its sync, so a cut of only one of them stays.
        timeline->goTo(95);
        QTest::keyClick(window, Qt::Key_E);
        CHECK(frames(0) == begin && !editor.message().isEmpty());
        // Nor can one of them slide without the other, and a clip at the end has nothing to slide against.
        QTest::keyClick(window, Qt::Key_F);
        CHECK(frames(0) == begin && !editor.message().isEmpty() && !editor.canUndo());
        QTest::mouseClick(window, Qt::LeftButton, {}, at(120, 0));
        QTest::keyClick(window, Qt::Key_F);
        CHECK(frames(0) == begin && editor.message().contains(QStringLiteral("both sides")));
        CHECK(editor.apply(LinkClips{{clips(editor, 0)[0].id, clips(editor, 0)[1].id, clips(editor, 1)[0].id, clips(editor, 1)[1].id}, false}));
        QTest::mouseClick(window, Qt::LeftButton, {}, at(80, 0));
        QTest::keyClick(window, Qt::Key_F);
        CHECK(frames(0) == (Ranges{{0, 51}, {51, 101}, {101, 150}}) && source(0, 1) == Rational{20} && frames(1) == (Ranges{{0, 50}, {50, 100}}));
        // As far as the file of the next clip reaches, a second before its start.
        for (int i = 0; i < 4; ++i) QTest::keyClick(window, Qt::Key_D, Qt::ShiftModifier);
        CHECK(frames(0) == (Ranges{{0, 25}, {25, 75}, {75, 150}}) && source(0, 1) == Rational{20} && source(0, 2) == Rational{1});
        CHECK(editor.message().contains(QStringLiteral("nothing more")));
    }

    // More tracks than fit: they scroll, and their names with them.
    {
        Session tall = *Session::create({25}, 48000);
        const AssetId any = *tall.addAsset({Rational{0}, Rational{40}});
        std::vector<InsertClip> parts;
        std::vector<TrackId> rows;
        for (int i = 0; i < 14; ++i) rows.push_back(tall.addTrack(i < 7 ? TrackKind::Video : TrackKind::Audio));
        for (const std::size_t i : {0u, 6u, 13u}) parts.push_back({rows[i], {{}, {}, any, {0, 100}, Rational{0}, Rational{1}, false}});
        CHECK(tall.apply(tall.revision(), parts));
        CHECK(place.mkdir(QStringLiteral("tall")) && ProjectStore::create(files, file("tall"), tall));
        CHECK(editor.openProject(url("tall")));
        timeline->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Z);
        QTest::qWait(50);
        const double line = timeline->rowHeight(), most = 14 * line - timeline->height();
        CHECK(most > 3 * line && timeline->scroll() == 0);
        const auto aligned = [&](int row, std::size_t track) {
            const auto* head = named(window->contentItem(), QStringLiteral("muted%1").arg(row));
            const double a = head->mapToScene({0, head->height() / 2}).y(), b = timeline->mapToScene(timeline->position(0, track)).y();
            return std::abs(a - b) <= 1;
        };
        const auto shows = [&](std::size_t track) {
            const double y = timeline->position(0, track).y();
            return y >= line / 2 && y <= timeline->height() - line / 2;
        };
        const auto roll = [&](const QQuickItem* over, int notches, Qt::KeyboardModifiers with) {
            const QPointF spot = over->mapToScene({20, 60});
            QWheelEvent turn(spot, window->mapToGlobal(spot), {}, {0, notches * 120}, Qt::NoButton, with, Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(window, &turn);
        };
        // Lines: the seven pictures from the top one, then the sounds.
        CHECK(aligned(0, 6) && shows(6) && !shows(13));
        roll(timeline, -1, Qt::ShiftModifier);
        CHECK(timeline->scroll() == line && timeline->origin() == 0 && aligned(3, 3));
        roll(named(window->contentItem(), QStringLiteral("heads")), -1, {});
        CHECK(timeline->scroll() == 2 * line);
        roll(timeline, -40, Qt::ShiftModifier);
        CHECK(timeline->scroll() == most && shows(13) && aligned(13, 13));
        save("window-scrolled.png");
        // What is clicked is what is shown there.
        QTest::mouseClick(window, Qt::LeftButton, {}, at(50, 13));
        CHECK(timeline->selected() == clips(editor, 13)[0].id && timeline->scroll() == most);
        // A drag beyond the edge brings hidden tracks into view.
        const QPoint grab = at(50, 13);
        QTest::mousePress(window, Qt::LeftButton, {}, grab);
        for (int i = 0; i < 8; ++i) QTest::mouseMove(window, timeline->mapToScene({timeline->position(50, 13).x(), -5. - i % 2}).toPoint(), 5);
        CHECK(timeline->scroll() < most);
        QTest::mouseMove(window, at(50, 9));
        QTest::mouseRelease(window, Qt::LeftButton, {}, at(50, 9));
        CHECK(clips(editor, 13).empty() && clips(editor, 9).size() == 1 && editor.undo());
        // Keys show the line that they select.
        timeline->goTo(10);
        for (int i = 0; i < 14; ++i) QTest::keyClick(window, Qt::Key_Up);
        CHECK(timeline->selected() == clips(editor, 6)[0].id && shows(6) && timeline->scroll() == 0);
        // The bar, and a taller window.
        auto* bar = window->findChild<QQuickItem*>(QStringLiteral("down"));
        const auto along = [&](double y) { return bar->mapToScene({bar->width() / 2, y}).toPoint(); };
        CHECK(bar->isVisible());
        QTest::mousePress(window, Qt::LeftButton, {}, along(20));
        QTest::mouseMove(window, along(60));
        QTest::mouseMove(window, along(bar->height()));
        QTest::mouseRelease(window, Qt::LeftButton, {}, along(bar->height()));
        CHECK(std::abs(timeline->scroll() - most) < 1);
        window->resize(1100, 1260);
        wait([&] { return timeline->height() >= 14 * line && timeline->scroll() == 0; });
        CHECK(!bar->isVisible());
        window->resize(1100, 700);
        wait([&] { return bar->isVisible(); });
        // Another project starts at the top.
        roll(timeline, -40, Qt::ShiftModifier);
        CHECK(timeline->scroll() > line);
        CHECK(place.mkdir(QStringLiteral("tall too")) && ProjectStore::create(files, file("tall too"), tall));
        CHECK(editor.openProject(url("tall too")) && timeline->scroll() == 0);
        CHECK(editor.openProject(url("many")));
    }

    // The edges between the panels.
    {
        wait([&] { return window->width() == 1100; });
        QTest::qWait(50);
        const auto item = [&](const char* name) { return named(window->contentItem(), QLatin1String(name)); };
        const auto size = [&](const char* name) { return QSizeF(item(name)->size()); };
        const auto drag = [&](const char* name, QPoint by) {
            auto* grip = item(name);
            const QPoint begin = grip->mapToScene({grip->width() / 2, grip->height() / 2}).toPoint();
            QTest::mousePress(window, Qt::LeftButton, {}, begin);
            QTest::mouseMove(window, begin + by / 2);
            QTest::mouseMove(window, begin + by);
            QTest::mouseRelease(window, Qt::LeftButton, {}, begin + by);
            QTest::qWait(50);
        };
        const auto twice = [&](const char* name) {
            auto* grip = item(name);
            QTest::mouseDClick(window, Qt::LeftButton, {}, grip->mapToScene({grip->width() / 2, grip->height() / 2}).toPoint());
            QTest::qWait(600); // the next press is not a third click
        };
        const auto* view = window->findChild<Preview*>();
        const QSizeF seen = view->size();
        const double high = timeline->height();
        CHECK(size("media").width() == 200);
        drag("mediaGrip", {60, 0});
        CHECK(size("media").width() == 260 && view->width() == seen.width() - 60);
        drag("fieldsGrip", {-40, 9});
        CHECK(view->width() == seen.width() - 100 && view->height() == seen.height());
        drag("tracksGrip", {0, -50});
        CHECK(timeline->height() == high + 50 && view->height() == seen.height() - 50);
        save("window-panels.png");
        // The picture keeps its room, and the tracks theirs.
        drag("mediaGrip", {900, 0});
        CHECK(size("media").width() == 1100 - 350 - 320);
        drag("tracksGrip", {0, 400});
        const double below = timeline->mapToScene({0, static_cast<double>(timeline->trackNames().size()) * timeline->rowHeight()}).y();
        CHECK(timeline->height() < high + 50 && below <= window->findChild<QQuickItem*>(QStringLiteral("soundDevice"))->mapToScene({0, 0}).y());
        // A smaller window shows less without forgetting the size.
        window->resize(1000, 700);
        wait([&] { return size("media").width() == 330; });
        window->resize(1100, 700);
        wait([&] { return size("media").width() == 430; });
        item("mediaGrip")->forceActiveFocus();
        QTest::keyClick(window, Qt::Key_Left);
        CHECK(size("media").width() == 410);
        // They are there again at the next start.
        wait([&] { return QSettings().value(QStringLiteral("panels/media")).toDouble() == 410; });
        {
            Editor other(files);
            QQmlApplicationEngine again;
            again.setInitialProperties({{QStringLiteral("editor"), QVariant::fromValue(&other)}});
            again.load(QUrl::fromLocalFile(QString::fromUtf8(argc > 1 ? argv[1] : MAIN_QML)));
            CHECK(again.rootObjects().size() == 1);
            auto* reopened = qobject_cast<QQuickWindow*>(again.rootObjects().constFirst());
            CHECK(QTest::qWaitForWindowExposed(reopened) && other.openProject(QUrl::fromLocalFile(third.path())));
            QTest::qWait(50);
            CHECK(named(reopened->contentItem(), QStringLiteral("media"))->width() == 410);
        }
        for (const char* name : {"mediaGrip", "fieldsGrip", "tracksGrip"}) twice(name);
        CHECK(size("media").width() == 200 && view->size() == seen && timeline->height() == high);
    }
    stillPictures(files);
    CHECK(warnings == 0);
    findsRecentProjects(files);
}
