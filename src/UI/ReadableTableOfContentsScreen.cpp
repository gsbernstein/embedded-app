#include "UI/ReadableTableOfContentsScreen.hpp"

#include <StringUtil/StringUtil.hpp>
#include <algorithm>
#include <string_view>
#include <unordered_map>

#include "Displays/TextInsets.hpp"
#include "sindarin-debug.h"

void ReadableTableOfContentsScreen::moveSelection(int delta) {
    auto newPage = menuView_.moveSelection(delta);
    if (newPage) {
        firstLoad_ = true;
    }
    setNeedsRerender();
}

auto ReadableTableOfContentsScreen::layout(LayoutContext &context, SolSize size) -> SolSize {
    const auto inset = 2;

    context.setViewFrame(backLabelView_, SolRect::fromSize(size),
                         LayoutOptionsSizeToFit | LayoutOptionsAlignTop | LayoutOptionsAlignLeft);

    auto insetRect =
        context.setViewFrame(menuView_, SolRect::fromSize(size).inset(inset),
                             LayoutOptionsSizeToFitVertical | LayoutOptionsAlignCenterVertical);

    return {size.width, insetRect.size.height + 2 * inset};
};

void ReadableTableOfContentsScreen::drawInRect(SolRect rect) {
    backLabelView_.draw();
    menuView_.draw();
}

void ReadableTableOfContentsScreen::render(DisplaySystem &display) {
    setNeedsLayout();
    setFrame(defaultFrameRect());
    draw();

    if (firstLoad_) {
        display.updateDisplay(DisplaySystem::UpdateType::PARTIAL, false);
        firstLoad_ = false;
    }

    menuView_.drawFastElements();
    display.updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR);
}

void ReadableTableOfContentsScreen::processCommand(RemoteCommand command) {
    switch (command) {
    case RemoteCommand::UP:
        moveSelection(-1);
        setNeedsRerender();
        break;
    case RemoteCommand::DOWN:
        moveSelection(1);
        setNeedsRerender();
        break;
    case RemoteCommand::ENTER:
    case RemoteCommand::RIGHT:
        setPlacemark();
        menuView_.executeSelectedItem();
        break;
    case RemoteCommand::BACK:
    case RemoteCommand::LEFT:
        firstLoad_ = true;
        setNeedsRerender();
        back();
        return;
    default:
        break;
    }
}

void ReadableTableOfContentsScreen::loadMenuItems() {
    menuView_.resetMenuItems();
    menuPlaces_.clear();
    chapterMenuIndices_.clear();
    auto epubFile =
        std::dynamic_pointer_cast<EPubFileRendererStream>(renderer_.getStream())->epubFile;
    const auto toc = epubFile->getToc();

    struct BookmarkEntry {
        std::shared_ptr<EPubPlace> place;
        uint32_t pageOffset;
    };
    std::unordered_map<size_t, std::vector<BookmarkEntry>> bookmarksByChapter;
    SpiramVector<std::shared_ptr<EPubPlace>> bookmarks;
    if (!localStore_.loadActiveBookmarks(readable_, bookmarks)) {
        log_w("Failed to load active bookmarks for %s", readable_->uuid.c_str());
    }
    auto stripFragment = [](std::string_view href) -> std::string_view {
        auto hashPos = href.find('#');
        return hashPos == std::string_view::npos ? href : href.substr(0, hashPos);
    };
    for (const auto &bookmarkPlace : bookmarks) {
        auto chapterIdx = epubFile->getChapterIdx(bookmarkPlace->getHRef());
        bool matchedByFragmentFallback = false;
        const auto bookmarkBaseHref = stripFragment(bookmarkPlace->getHRef());
        if (chapterIdx < 0 || static_cast<size_t>(chapterIdx) >= toc.size() ||
            stripFragment(toc[static_cast<size_t>(chapterIdx)].href) != bookmarkBaseHref) {
            for (size_t i = 0; i < toc.size(); ++i) {
                if (stripFragment(toc[i].href) == bookmarkBaseHref) {
                    chapterIdx = static_cast<decltype(chapterIdx)>(i);
                    matchedByFragmentFallback = true;
                    break;
                }
            }
        }
        if (chapterIdx < 0 || static_cast<size_t>(chapterIdx) >= toc.size()) {
            log_d("Bookmark not found in TOC, skipping: %s", bookmarkPlace->getHRef().c_str());
            continue;
        }
        auto spineIdx = renderer_.getStreamPlace(bookmarkPlace).getSpineIdx();
        uint32_t previousSpineOffset = 0;
        if (!matchedByFragmentFallback && spineIdx >= 0) {
            previousSpineOffset = epubFile->getOffsetPreviousSpineItemsInChapter(spineIdx);
        }
        uint32_t pageOffset =
            toc[chapterIdx].epubOffset + previousSpineOffset + bookmarkPlace->getOffset();
        bookmarksByChapter[static_cast<size_t>(chapterIdx)].push_back({bookmarkPlace, pageOffset});
    }
    for (auto &[chapterIdx, entries] : bookmarksByChapter) {
        std::stable_sort(entries.begin(), entries.end(),
                         [](const BookmarkEntry &a, const BookmarkEntry &b) {
            return a.pageOffset < b.pageOffset;
        });
    }

    for (size_t i = 0; i < toc.size(); ++i) {
        const EPubTocChapter &chapter = toc[i];
        std::string title = std::string(chapter.title);
        if (!chapter.inSubsectionHref.empty()) {
            title = StringFormat("  %s", chapter.title.c_str());
        }
        chapterMenuIndices_.push_back(menuPlaces_.size());
        addMenuItem(std::make_shared<MenuItemTOC>(
            title, Commify(SOL_PAGE_NUMBER(chapter.epubOffset)), [this]() { back(); }));
        menuPlaces_.push_back(std::make_shared<EPubPlace>(0, std::string(chapter.href)));

        auto it = bookmarksByChapter.find(i);
        if (it != bookmarksByChapter.end()) {
            for (const auto &entry : it->second) {
                addMenuItem(std::make_shared<MenuItemTOC>(
                    "  Bookmark", Commify(SOL_PAGE_NUMBER(entry.pageOffset)),
                    [this]() { back(); }));
                menuPlaces_.push_back(entry.place);
            }
        }
    }
}

void ReadableTableOfContentsScreen::setPlacemark() {
    auto selectedIndex = menuView_.getSelectedIndex();
    if (selectedIndex >= menuPlaces_.size()) {
        return;
    }
    auto destination = menuPlaces_[selectedIndex];
    if (!localStore_.recordNavigationJump(readable_, renderer_.getCurrentPlace(), destination)) {
        log_w("Failed to save navigation history for %s", readable_->uuid.c_str());
    }
    readable_->place = destination;
    renderer_.setCurrentPlace(readable_->place);
    prefs_.readablePlace.set(readable_->shortenedUuid.c_str(), readable_->place->str());
    prefs_.readablePlaceChanged.set(readable_->shortenedUuid.c_str(), true);
    prefs_.lastReadTime.set(readable_->shortenedUuid.c_str(),
                            SolClock::getInstance().getEpochTime());
    telemetry_.logMetric(TelemetryField::METRIC_SET_PLACEMARK, readable_->shortenedUuid.c_str(),
                         readable_->telemetryPlacemarkMetrics());
}

void ReadableTableOfContentsScreen::setNearestChapterSelection(
    const std::shared_ptr<Place> &placeInFile) {
    int nearestChapter = 0;
    if (placeInFile->isFor(DocType::EPUB)) {
        auto epubFile =
            std::dynamic_pointer_cast<EPubFileRendererStream>(renderer_.getStream())->epubFile;
        auto ePubPlace = std::dynamic_pointer_cast<EPubPlace>(placeInFile);

        nearestChapter = epubFile->getChapterIdx(ePubPlace->getHRef());

        if (nearestChapter == -1) {
            log_w("Unable to find nearest chapter for %s", ePubPlace->getHRef().c_str());
            nearestChapter = 0;
        }
    }
    size_t selectedIndex = 0;
    if (nearestChapter >= 0 && static_cast<size_t>(nearestChapter) < chapterMenuIndices_.size()) {
        selectedIndex = chapterMenuIndices_[static_cast<size_t>(nearestChapter)];
    }
    menuView_.setSelectedIndex(selectedIndex);
}
