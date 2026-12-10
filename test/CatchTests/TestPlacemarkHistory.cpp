#include <Defer/Defer.hpp>
#include <Renderer/RendererStream.hpp>
#include <StringUtil/StringUtil.hpp>
#include <catch_amalgamated.hpp>
#include <filesystem>

// Allow access to menuView_.menuItems_ from tests
#define protected public
#define private public
#include "Misc/Telemetry.hpp"
#include "Storage/LocalStore.hpp"
#include "Storage/PosixFileSystem.hpp"
#include "UI/Menu/MenuItemTOC.hpp"
#include "UI/ReadablePlacemarkHistoryScreen.hpp"
#include "ViewTestCommon.hpp"
#undef protected
#undef private

extern Font fontFace0;

TEST_CASE("Placemark history resolves multi-spine chapter titles and page numbers") {
    auto pathTemplate =
        (std::filesystem::temp_directory_path() / "sol-placemark-history-XXXXXX").string();
    auto *directory = mkdtemp(pathTemplate.data());
    REQUIRE(directory != nullptr);
    const std::filesystem::path directoryPath(directory);
    defer { std::filesystem::remove_all(directoryPath); };

    auto display = createDisplay();
    PosixFileSystem historyFs(directoryPath.string());
    PosixFileSystem epubFs("./test/CatchTests/EPubTestData");
    PreferencesStore prefs;
    prefs.begin((directoryPath / "prefs.ini").string().c_str());
    Telemetry telemetry(historyFs, prefs);
    Battery battery(historyFs, prefs, telemetry);
    auto solDrm = std::make_shared<SolDrm>(prefs);
    LocalStore store(historyFs, prefs, battery, telemetry, solDrm);

    auto readable = std::make_shared<Readable>();
    readable->uuid = "multi-spine-test";
    readable->shortenedUuid = "multi-spine-test";
    readable->title = "Test Book Fallback";

    auto startPlace = std::make_shared<EPubPlace>(256, "part8_split_000.html");
    auto splitPlace = std::make_shared<EPubPlace>(512, "part8_split_002.html");
    auto otherPlace = std::make_shared<EPubPlace>(128, "part1.xhtml");
    REQUIRE(store.recordNavigationJump(readable, startPlace, splitPlace));
    REQUIRE(store.recordNavigationJump(readable, splitPlace, otherPlace));

    Renderer renderer(*display, display->defaultTextRect(), FontHandle{&fontFace0});
    auto stream = epubFs.newEPubRendererStream("/book/88e192cd-3af3-4c1a-9452-269e85ecbd90.epub",
                                               solDrm);
    REQUIRE(stream != nullptr);
    renderer.setStream(stream);
    renderer.setCurrentPlace(otherPlace);

    auto screen = std::make_shared<ReadablePlacemarkHistoryScreen>(prefs, store, readable, renderer,
                                                                   *display, telemetry);
    REQUIRE(screen->loadMenuItems());

    const auto &items = screen->menuView_.menuItems_;
    REQUIRE(items.size() == 2);

    auto splitItem = std::dynamic_pointer_cast<MenuItemTOC>(items[0]);
    auto startItem = std::dynamic_pointer_cast<MenuItemTOC>(items[1]);
    REQUIRE(splitItem != nullptr);
    REQUIRE(startItem != nullptr);

    REQUIRE(splitItem->title() == "Chapter 9");
    REQUIRE(startItem->title() == "Chapter 9");

    auto epubFile = stream->epubFile;
    auto chapterIdx = epubFile->getChapterIdx("part8_split_002.html");
    REQUIRE(chapterIdx >= 0);
    const auto toc = epubFile->getToc();
    const auto &chapter = toc[chapterIdx];
    auto splitSpineIdx = renderer.getStreamPlace(splitPlace).getSpineIdx();
    auto previousSpineOffset = epubFile->getOffsetPreviousSpineItemsInChapter(splitSpineIdx);
    REQUIRE(previousSpineOffset > 0);

    REQUIRE(splitItem->place() ==
            Commify(SOL_PAGE_NUMBER(chapter.epubOffset + previousSpineOffset + 512)));
    REQUIRE(splitItem->place() != Commify(SOL_PAGE_NUMBER(512)));
    REQUIRE(startItem->place() == Commify(SOL_PAGE_NUMBER(chapter.epubOffset + 256)));
}
