#include "UI/ReadablePlacemarkHistoryScreen.hpp"

#include <EPubFile/EPubToc.hpp>
#include <StringUtil/StringUtil.hpp>

#include "UI/RootUI.hpp"

void ReadablePlacemarkHistoryScreen::moveSelection(int delta) {
    auto newPage = menuView_.moveSelection(delta);
    if (newPage) {
        firstLoad_ = true;
    }
    setNeedsRerender();
}

auto ReadablePlacemarkHistoryScreen::layout(LayoutContext &context, SolSize size) -> SolSize {
    const auto inset = 2;

    context.setViewFrame(backLabelView_, SolRect::fromSize(size),
                         LayoutOptionsSizeToFit | LayoutOptionsAlignTop | LayoutOptionsAlignLeft);

    auto insetRect =
        context.setViewFrame(menuView_, SolRect::fromSize(size).inset(inset),
                             LayoutOptionsSizeToFitVertical | LayoutOptionsAlignCenterVertical);

    return {size.width, insetRect.size.height + 2 * inset};
};

void ReadablePlacemarkHistoryScreen::drawInRect(SolRect rect) {
    backLabelView_.draw();
    menuView_.draw();
}

void ReadablePlacemarkHistoryScreen::render(DisplaySystem &display) {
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

void ReadablePlacemarkHistoryScreen::processCommand(RemoteCommand command) {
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

auto ReadablePlacemarkHistoryScreen::loadMenuItems() -> bool {
    menuView_.resetMenuItems();
    SpiramVector<std::shared_ptr<EPubPlace>> history;
    if (!localStore_.loadNavigationHistory(readable_, history)) {
        RootUI::getInstance().showTemporaryMessage("Unable to load navigation history.");
        return false;
    }
    if (history.empty()) {
        RootUI::getInstance().showTemporaryMessage("No navigation history yet.");
        return false;
    }

    auto epubFile =
        std::dynamic_pointer_cast<EPubFileRendererStream>(renderer_.getStream())->epubFile;
    const auto &toc = epubFile->getToc();

    bool addedItem = false;
    for (const auto &place : history) {
        if (*place == *renderer_.getCurrentPlace()) {
            continue;
        }
        std::string chapterTitle;
        uint32_t pageOffset = place->getOffset();
        auto chapterIdx = epubFile->getChapterIdx(place->getHRef());
        if (chapterIdx >= 0 && static_cast<size_t>(chapterIdx) < toc.size()) {
            const auto &chapter = toc[chapterIdx];
            if (!chapter.title.empty()) {
                chapterTitle = chapter.title;
            }
            auto spineIdx = renderer_.getStreamPlace(place).getSpineIdx();
            auto previousSpineOffset = epubFile->getOffsetPreviousSpineItemsInChapter(spineIdx);
            pageOffset = chapter.epubOffset + previousSpineOffset + place->getOffset();
        } else {
            log_d("Placemark not found in TOC, using readable title: %s",
                  place->getHRef().c_str());
        }
        if (chapterTitle.empty()) {
            chapterTitle = std::string(readable_->title);
        }
        addMenuItem(std::make_shared<MenuItemTOC>(
            chapterTitle, Commify(SOL_PAGE_NUMBER(pageOffset)), [this, place]() {
                setPlacemark(place);
                back();
            }));
        addedItem = true;
    }
    if (!addedItem) {
        RootUI::getInstance().showTemporaryMessage("No navigation history yet.");
    }
    return addedItem;
}

void ReadablePlacemarkHistoryScreen::setPlacemark(const std::shared_ptr<Place> &place) {
    if (!localStore_.recordNavigationJump(readable_, renderer_.getCurrentPlace(), place)) {
        log_w("Failed to save navigation history for %s", readable_->uuid.c_str());
    }
    readable_->place = place;
    renderer_.setCurrentPlace(readable_->place);
    prefs_.readablePlace.set(readable_->shortenedUuid.c_str(), readable_->place->str());
    prefs_.readablePlaceChanged.set(readable_->shortenedUuid.c_str(), true);
    prefs_.lastReadTime.set(readable_->shortenedUuid.c_str(),
                            SolClock::getInstance().getEpochTime());
    telemetry_.logMetric(TelemetryField::METRIC_SET_PLACEMARK, readable_->shortenedUuid.c_str(),
                         readable_->telemetryPlacemarkMetrics());
}
