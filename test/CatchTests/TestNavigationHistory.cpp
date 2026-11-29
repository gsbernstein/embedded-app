#include <Defer/Defer.hpp>
#include <catch_amalgamated.hpp>
#include <filesystem>

#include "Storage/LocalStore.hpp"
#include "Storage/PosixFileSystem.hpp"
#include "UI/ReadablePlacemarkHistoryScreen.hpp"
#include "UI/ReadableTableOfContentsScreen.hpp"
#include "ViewTestCommon.hpp"

TEST_CASE("Local EPUB navigation history", "[.][navigation-history]") {
    auto pathTemplate = (std::filesystem::temp_directory_path() / "sol-history-XXXXXX").string();
    auto *directory = mkdtemp(pathTemplate.data());
    REQUIRE(directory != nullptr);
    const std::filesystem::path directoryPath(directory);
    defer { std::filesystem::remove_all(directoryPath); };

    PosixFileSystem fs(directoryPath.string());
    PreferencesStore prefs;
    prefs.begin((directoryPath / "prefs.ini").string().c_str());
    Telemetry telemetry(fs, prefs);
    Battery battery(fs, prefs, telemetry);
    auto solDrm = std::make_shared<SolDrm>(prefs);
    LocalStore store(fs, prefs, battery, telemetry, solDrm);
    auto readable = std::make_shared<Readable>();
    readable->uuid = "local-history-test";
    readable->shortenedUuid = "local-history-test";
    auto a = std::make_shared<EPubPlace>(0, "chapter-a.xhtml");
    auto b = std::make_shared<EPubPlace>(1234, "chapter-b.xhtml");
    auto c = std::make_shared<EPubPlace>(1234, "chapter-c.xhtml");
    readable->place = a;
    SpiramVector<std::shared_ptr<EPubPlace>> history;

    SECTION("Missing history starts empty and no-op jumps do not create it") {
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.empty());
        REQUIRE(store.recordNavigationJump(readable, readable->place, a));
        REQUIRE_FALSE(fs.exists(readable->navigationHistoryFilePath()));
    }

    SECTION("Departure pages are newest first, unique, and survive reopening") {
        REQUIRE(store.recordNavigationJump(readable, readable->place, b));
        readable->place = b;
        REQUIRE(store.recordNavigationJump(readable, readable->place, c));
        readable->place = c;
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 2);
        REQUIRE(*history[0] == *b);
        REQUIRE(*history[1] == *a);

        REQUIRE(store.recordNavigationJump(readable, readable->place, a));
        readable->place = a;
        REQUIRE(store.recordNavigationJump(readable, readable->place, b));
        readable->place = b;
        LocalStore reopened(fs, prefs, battery, telemetry, solDrm);
        REQUIRE(reopened.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 2);
        REQUIRE(*history[0] == *a);
        REQUIRE(*history[1] == *c);
        a->setOffset(99);
        REQUIRE(history[0]->getOffset() == 0);
    }

    SECTION("Server history cannot overwrite or remove local history") {
        REQUIRE(store.recordNavigationJump(readable, readable->place, b));
        REQUIRE_FALSE(store.processReadablePlacemarkHistory(readable, {}));
        UserReadablePlacemarkHistory remote;
        remote.ePubPlace = c;
        REQUIRE(store.processReadablePlacemarkHistory(readable, {remote}));
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 1);
        REQUIRE(*history.front() == *a);
    }

    SECTION("Deleting a readable removes its history") {
        REQUIRE(store.recordNavigationJump(readable, readable->place, b));
        UserReadable userReadable;
        userReadable.readable = readable;
        userReadable.uuid = readable->uuid;
        ReadablesVector readables{readable};
        store.processReadableDeletion({userReadable}, readables);
        REQUIRE_FALSE(fs.exists(readable->navigationHistoryFilePath()));
    }

    SECTION("Invalid history is reported rather than replaced") {
        REQUIRE(fs.createDir("/navigation_history"));
        auto file = fs.open(readable->navigationHistoryFilePath(), FILE_WRITE, true);
        REQUIRE(file);
        REQUIRE(file.write('{') == 1);
        file.close();
        REQUIRE_FALSE(store.loadNavigationHistory(readable, history));
        REQUIRE_FALSE(store.recordNavigationJump(readable, readable->place, b));
        REQUIRE(fs.size(readable->navigationHistoryFilePath()) == 1);
    }

    SECTION("Invalid positions are reported") {
        REQUIRE_FALSE(
            store.recordNavigationJump(readable, readable->place, std::make_shared<TxtPlace>(1)));
        REQUIRE_FALSE(store.recordNavigationJump(readable, readable->place, nullptr));
    }

    SECTION("Failed writes are reported and retain the previous history") {
        REQUIRE(store.recordNavigationJump(readable, readable->place, b));
        class ReadOnlyFileSystem : public PosixFileSystem {
        public:
            using PosixFileSystem::PosixFileSystem;
            auto open(const std::string &path, const char *mode, bool create) const
                -> SFile override {
                if (strcmp(mode, FILE_WRITE) == 0) {
                    return {};
                }
                return PosixFileSystem::open(path, mode, create);
            }
        };
        ReadOnlyFileSystem readOnlyFs(directoryPath.string());
        LocalStore readOnlyStore(readOnlyFs, prefs, battery, telemetry, solDrm);
        REQUIRE_FALSE(readOnlyStore.recordNavigationJump(readable, b, c));
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 1);
        REQUIRE(*history.front() == *a);
    }

    SECTION("Failed replacements retain history and clean up the temporary file") {
        REQUIRE(store.recordNavigationJump(readable, a, b));
        class RenameFailFileSystem : public PosixFileSystem {
        public:
            using PosixFileSystem::PosixFileSystem;
            auto rename(const std::string &, const std::string &) -> bool override { return false; }
        };
        RenameFailFileSystem failingFs(directoryPath.string());
        LocalStore failingStore(failingFs, prefs, battery, telemetry, solDrm);
        REQUIRE_FALSE(failingStore.recordNavigationJump(readable, b, c));
        REQUIRE_FALSE(fs.exists(readable->navigationHistoryFilePath() + ".tmp"));
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 1);
        REQUIRE(*history.front() == *a);
    }

    SECTION("Contents and History save departure pages before navigating") {
        auto display = createDisplay();
        PosixFileSystem assets("./test/CatchTests/TestData");
        auto doc = LoadJsonDoc(assets, "/readables.json");
        REQUIRE(readable->fromJson((*doc)["readables"][1]));
        auto [path, size] = LocalStore::readableFilePathForReading(assets, readable);
        auto stream = assets.newEPubRendererStream(path.c_str(), solDrm);
        REQUIRE(stream);
        Renderer renderer(*display, display->defaultTextRect(), FontHandle{&fontFace0});
        renderer.setStream(stream);
        auto chapter = stream->epubFile->getToc().front();
        auto departure = std::make_shared<EPubPlace>(567, std::string(chapter.href));
        readable->place = departure;
        renderer.setCurrentPlace(departure);

        ReadableTableOfContentsScreen contents(prefs, readable, renderer, *display, telemetry,
                                               store);
        contents.loadMenuItems();
        bool returned = false;
        contents.setBackCallback([&returned]() { returned = true; });
        contents.processCommand(RemoteCommand::BACK);
        REQUIRE(returned);
        REQUIRE_FALSE(fs.exists(readable->navigationHistoryFilePath()));
        returned = false;
        contents.processCommand(RemoteCommand::ENTER);
        REQUIRE(returned);
        REQUIRE(readable->place->getOffset() == 0);
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 1);
        REQUIRE(*history.front() == *departure);

        ReadablePlacemarkHistoryScreen historyScreen(prefs, store, readable, renderer, *display,
                                                     telemetry);
        returned = false;
        historyScreen.setBackCallback([&returned]() { returned = true; });
        REQUIRE(historyScreen.loadMenuItems());
        historyScreen.processCommand(RemoteCommand::ENTER);
        REQUIRE(returned);
        REQUIRE(*readable->place == *departure);
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 1);
        REQUIRE(history.front()->getOffset() == 0);
        REQUIRE(prefs.readablePlace.get(readable->shortenedUuid.c_str()) == departure->str());
        REQUIRE(prefs.readablePlaceChanged.get(readable->shortenedUuid.c_str()));

        REQUIRE(historyScreen.loadMenuItems());
        historyScreen.processCommand(RemoteCommand::ENTER);
        REQUIRE(readable->place->getOffset() == 0);
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 1);
        REQUIRE(*history.front() == *departure);

        readable->place = std::make_shared<EPubPlace>(0, "");
        renderer.renderPage(readable->place);
        auto firstPage = renderer.getCurrentPlace();
        REQUIRE_FALSE(std::dynamic_pointer_cast<EPubPlace>(firstPage)->getHRef().empty());
        contents.processCommand(RemoteCommand::ENTER);
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(*history.front() == *firstPage);
    }
}
