#include <Defer/Defer.hpp>
#include <catch_amalgamated.hpp>
#include <filesystem>

// Allow access to MenuView internals in Contents tests
#define protected public
#define private public
#include "Storage/LocalStore.hpp"
#include "Storage/PosixFileSystem.hpp"
#include "UI/Menu/MenuItemTOC.hpp"
#include "UI/ReadablePlacemarkHistoryScreen.hpp"
#include "UI/ReadableTableOfContentsScreen.hpp"
#include "ViewTestCommon.hpp"
#undef protected
#undef private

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

    class ReadOnlyFileSystem : public PosixFileSystem {
    public:
        using PosixFileSystem::PosixFileSystem;
        auto open(const std::string &path, const char *mode, bool create) const -> SFile override {
            if (strcmp(mode, FILE_WRITE) == 0) {
                return {};
            }
            return PosixFileSystem::open(path, mode, create);
        }
    };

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

    SECTION("History is capped at the maximum number of entries") {
        constexpr size_t TOTAL_JUMPS = LocalStore::MAX_NAVIGATION_HISTORY_ENTRIES + 5;
        for (size_t i = 0; i < TOTAL_JUMPS; ++i) {
            auto from = std::make_shared<EPubPlace>(static_cast<uint32_t>(i + 1),
                                                    StringFormat("ch-%zu.xhtml", i));
            auto to = std::make_shared<EPubPlace>(static_cast<uint32_t>(i + 2),
                                                  StringFormat("ch-%zu.xhtml", i + 1));
            REQUIRE(store.recordNavigationJump(readable, from, to));
        }
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == LocalStore::MAX_NAVIGATION_HISTORY_ENTRIES);
        REQUIRE(history.front()->getHRef() == StringFormat("ch-%zu.xhtml", TOTAL_JUMPS - 1));
        REQUIRE(history.back()->getHRef() == "ch-5.xhtml");
    }

    SECTION("Contents and History still navigate when saving history fails") {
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
        auto seedDeparture = std::make_shared<EPubPlace>(567, std::string(chapter.href));
        auto seedDestination = std::make_shared<EPubPlace>(890, std::string(chapter.href));
        REQUIRE(store.recordNavigationJump(readable, seedDeparture, seedDestination));

        ReadOnlyFileSystem readOnlyFs(directoryPath.string());
        LocalStore readOnlyStore(readOnlyFs, prefs, battery, telemetry, solDrm);

        auto departure = std::make_shared<EPubPlace>(321, std::string(chapter.href));
        readable->place = departure;
        renderer.setCurrentPlace(departure);

        ReadableTableOfContentsScreen contents(prefs, readable, renderer, *display, telemetry,
                                               readOnlyStore);
        contents.loadMenuItems();
        bool returned = false;
        contents.setBackCallback([&returned]() { returned = true; });
        contents.processCommand(RemoteCommand::ENTER);
        REQUIRE(returned);
        REQUIRE(readable->place->getOffset() == 0);

        ReadablePlacemarkHistoryScreen historyScreen(prefs, readOnlyStore, readable, renderer,
                                                     *display, telemetry);
        returned = false;
        historyScreen.setBackCallback([&returned]() { returned = true; });
        REQUIRE(historyScreen.loadMenuItems());
        historyScreen.processCommand(RemoteCommand::ENTER);
        REQUIRE(returned);
        REQUIRE(*readable->place == *seedDeparture);
    }

    SECTION("FATFS-style rename rejects existing destination and preserves history on failure") {
        class FatLikePosixFileSystem : public PosixFileSystem {
        public:
            using PosixFileSystem::PosixFileSystem;
            mutable bool failNextTmpToTarget = false;

            auto rename(const std::string &from, const std::string &to) -> bool override {
                if (exists(to)) {
                    return false;
                }
                if (failNextTmpToTarget && from.size() >= 4 &&
                    from.compare(from.size() - 4, 4, ".tmp") == 0) {
                    failNextTmpToTarget = false;
                    return false;
                }
                return PosixFileSystem::rename(from, to);
            }
        };

        FatLikePosixFileSystem fatFs(directoryPath.string());
        LocalStore fatStore(fatFs, prefs, battery, telemetry, solDrm);

        REQUIRE(fatStore.recordNavigationJump(readable, a, b));
        REQUIRE(fatStore.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 1);
        REQUIRE(*history[0] == *a);

        REQUIRE(fatStore.recordNavigationJump(readable, b, c));
        REQUIRE_FALSE(fatFs.exists(readable->navigationHistoryFilePath() + ".tmp"));
        REQUIRE_FALSE(fatFs.exists(readable->navigationHistoryFilePath() + ".bak"));
        REQUIRE(fatStore.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 2);
        REQUIRE(*history[0] == *b);
        REQUIRE(*history[1] == *a);

        fatFs.failNextTmpToTarget = true;
        REQUIRE_FALSE(fatStore.recordNavigationJump(readable, c, a));
        REQUIRE_FALSE(fatFs.exists(readable->navigationHistoryFilePath() + ".tmp"));
        REQUIRE_FALSE(fatFs.exists(readable->navigationHistoryFilePath() + ".bak"));
        REQUIRE(fatStore.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 2);
        REQUIRE(*history[0] == *b);
        REQUIRE(*history[1] == *a);
    }

    SECTION("Active bookmarks replay toggle log and deduplicate") {
        SpiramVector<std::shared_ptr<EPubPlace>> bookmarks;
        REQUIRE(store.loadActiveBookmarks(readable, bookmarks));
        REQUIRE(bookmarks.empty());

        REQUIRE(fs.createDir("/bookmarks"));
        auto file = fs.open(readable->bookmarkFilePath(), FILE_WRITE, true);
        REQUIRE(file);
        const std::string logContent =
            "+ [EPUB;offset:100,href:part1.xhtml] [EPUB;offset:300,href:part1.xhtml]\n"
            "+ [EPUB;offset:100,href:part1.xhtml] [EPUB;offset:300,href:part1.xhtml]\n"
            "+ [EPUB;offset:500,href:part2.xhtml] [EPUB;offset:800,href:part2.xhtml]\n"
            "- [EPUB;offset:450,href:part2.xhtml] [EPUB;offset:750,href:part2.xhtml]\n"
            "+ [EPUB;offset:512,href:part8_split_002.html] "
            "[EPUB;offset:700,href:part8_split_002.html]\n";
        REQUIRE(file.write(reinterpret_cast<const uint8_t *>(logContent.data()),
                           logContent.size()) == logContent.size());
        file.close();

        REQUIRE(store.loadActiveBookmarks(readable, bookmarks));
        REQUIRE(bookmarks.size() == 2);
        REQUIRE(*bookmarks[0] == EPubPlace(100, "part1.xhtml"));
        REQUIRE(*bookmarks[1] == EPubPlace(512, "part8_split_002.html"));

        // Repeated '+' with same start updates lastPlace (last-write-wins),
        // and '-' range clears bookmarks whose start or midpoint falls in [first, last].
        auto file2 = fs.open(readable->bookmarkFilePath(), FILE_WRITE, true);
        REQUIRE(file2);
        const std::string rangeLog =
            "+ [EPUB;offset:100,href:part3.xhtml] [EPUB;offset:120,href:part3.xhtml]\n"
            "+ [EPUB;offset:100,href:part3.xhtml] [EPUB;offset:500,href:part3.xhtml]\n"
            "- [EPUB;offset:250,href:part3.xhtml] [EPUB;offset:350,href:part3.xhtml]\n"
            "+ [EPUB;offset:100,href:part4.xhtml] [EPUB;offset:300,href:part4.xhtml]\n"
            "+ [EPUB;offset:200,href:part4.xhtml] [EPUB;offset:400,href:part4.xhtml]\n"
            "- [EPUB;offset:50,href:part4.xhtml] [EPUB;offset:150,href:part4.xhtml]\n";
        REQUIRE(file2.write(reinterpret_cast<const uint8_t *>(rangeLog.data()), rangeLog.size()) ==
                rangeLog.size());
        file2.close();

        REQUIRE(store.loadActiveBookmarks(readable, bookmarks));
        REQUIRE(bookmarks.size() == 1);
        REQUIRE(*bookmarks[0] == EPubPlace(200, "part4.xhtml"));
    }

    SECTION("Contents displays active bookmarks inline and records jumps to them") {
        auto display = createDisplay();
        PosixFileSystem epubFs("./test/CatchTests/EPubTestData");
        auto stream =
            epubFs.newEPubRendererStream("/book/88e192cd-3af3-4c1a-9452-269e85ecbd90.epub", solDrm);
        REQUIRE(stream);
        Renderer renderer(*display, display->defaultTextRect(), FontHandle{&fontFace0});
        renderer.setStream(stream);

        REQUIRE(fs.createDir("/bookmarks"));
        auto file = fs.open(readable->bookmarkFilePath(), FILE_WRITE, true);
        REQUIRE(file);
        const std::string logContent =
            "+ [EPUB;offset:512,href:part8_split_002.html] "
            "[EPUB;offset:700,href:part8_split_002.html]\n"
            "+ [EPUB;offset:256,href:part8_split_000.html] "
            "[EPUB;offset:400,href:part8_split_000.html]\n"
            "+ [EPUB;offset:1000,href:part1.xhtml] [EPUB;offset:1200,href:part1.xhtml]\n";
        REQUIRE(file.write(reinterpret_cast<const uint8_t *>(logContent.data()),
                           logContent.size()) == logContent.size());
        file.close();

        auto departure = std::make_shared<EPubPlace>(42, "part2.xhtml");
        readable->place = departure;
        renderer.setCurrentPlace(departure);

        ReadableTableOfContentsScreen contents(prefs, readable, renderer, *display, telemetry,
                                               store);
        contents.loadMenuItems();

        const auto toc = stream->epubFile->getToc();
        const auto &items = contents.menuView_.menuItems_;
        REQUIRE(items.size() == toc.size() + 3);

        auto chapter1Bm = std::dynamic_pointer_cast<MenuItemTOC>(items[3]);
        REQUIRE(chapter1Bm != nullptr);
        REQUIRE(chapter1Bm->title() == "  Bookmark");
        REQUIRE(chapter1Bm->place() == Commify(SOL_PAGE_NUMBER(toc[2].epubOffset + 1000)));

        auto chapter2Item = std::dynamic_pointer_cast<MenuItemTOC>(items[4]);
        REQUIRE(chapter2Item != nullptr);
        REQUIRE(chapter2Item->title() == "Chapter 2");

        auto chapter9Item = std::dynamic_pointer_cast<MenuItemTOC>(items[11]);
        REQUIRE(chapter9Item != nullptr);
        REQUIRE(chapter9Item->title() == "Chapter 9");

        auto ch9BmFirst = std::dynamic_pointer_cast<MenuItemTOC>(items[12]);
        auto ch9BmSplit = std::dynamic_pointer_cast<MenuItemTOC>(items[13]);
        REQUIRE(ch9BmFirst != nullptr);
        REQUIRE(ch9BmSplit != nullptr);
        REQUIRE(ch9BmFirst->title() == "  Bookmark");
        REQUIRE(ch9BmFirst->place() == Commify(SOL_PAGE_NUMBER(toc[10].epubOffset + 256)));

        auto splitPlace = std::make_shared<EPubPlace>(512, "part8_split_002.html");
        auto splitSpineIdx = renderer.getStreamPlace(splitPlace).getSpineIdx();
        auto previousSpineOffset =
            stream->epubFile->getOffsetPreviousSpineItemsInChapter(splitSpineIdx);
        REQUIRE(previousSpineOffset > 0);
        REQUIRE(ch9BmSplit->title() == "  Bookmark");
        REQUIRE(ch9BmSplit->place() ==
                Commify(SOL_PAGE_NUMBER(toc[10].epubOffset + previousSpineOffset + 512)));

        contents.setNearestChapterSelection(splitPlace);
        REQUIRE(contents.menuView_.getSelectedIndex() == 11);

        contents.processCommand(RemoteCommand::DOWN);
        contents.processCommand(RemoteCommand::DOWN);
        REQUIRE(contents.menuView_.getSelectedIndex() == 13);

        bool returned = false;
        contents.setBackCallback([&returned]() { returned = true; });
        contents.processCommand(RemoteCommand::ENTER);
        REQUIRE(returned);
        REQUIRE(*readable->place == *splitPlace);
        REQUIRE(store.loadNavigationHistory(readable, history));
        REQUIRE(history.size() == 1);
        REQUIRE(*history.front() == *departure);
    }
}
