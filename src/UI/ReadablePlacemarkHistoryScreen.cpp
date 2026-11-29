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
        display.updateDisplay(DisplaySystem::UpdateType::FULL, false);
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

    // Load a map of chapter href to title and accumulated offset
    auto epubFile =
        std::dynamic_pointer_cast<EPubFileRendererStream>(renderer_.getStream())->epubFile;
    std::unordered_map<SpiramString, std::string> chapterHrefToTitle;
    std::unordered_map<SpiramString, int> chapterHrefToOffset;
    for (const EPubTocChapter &chapter : epubFile->getToc()) {
        SpiramString href = chapter.href;
        if (chapter.title.empty()) {
            // Use book title if chapter title is empty
            chapterHrefToTitle[href] = readable_->title;
        } else {
            chapterHrefToTitle[href] = chapter.title;
        }
        chapterHrefToOffset[href] = chapter.epubOffset;
    }

    bool addedItem = false;
    for (const auto &place : history) {
        if (*place == *renderer_.getCurrentPlace()) {
            continue;
        }
        auto chapterTitle = chapterHrefToTitle[place->getHRef()];
        if (chapterTitle.empty()) {
            log_d("Placemark not found in TOC, using readable title: %s", place->getHRef().c_str());
            chapterTitle = readable_->title;
        }
        addMenuItem(std::make_shared<MenuItemTOC>(
            chapterTitle,
            Commify(SOL_PAGE_NUMBER(chapterHrefToOffset[place->getHRef()] + place->getOffset())),
            [this, place]() {
            if (setPlacemark(place)) {
                back();
            }
        }));
        addedItem = true;
    }
    if (!addedItem) {
        RootUI::getInstance().showTemporaryMessage("No navigation history yet.");
    }
    return addedItem;
}

auto ReadablePlacemarkHistoryScreen::setPlacemark(const std::shared_ptr<Place> &place) -> bool {
    if (!localStore_.recordNavigationJump(readable_, renderer_.getCurrentPlace(), place)) {
        RootUI::getInstance().showTemporaryMessage("Unable to save navigation history.");
        return false;
    }
    readable_->place = place;
    renderer_.setCurrentPlace(readable_->place);
    prefs_.readablePlace.set(readable_->shortenedUuid.c_str(), readable_->place->str());
    prefs_.readablePlaceChanged.set(readable_->shortenedUuid.c_str(), true);
    prefs_.lastReadTime.set(readable_->shortenedUuid.c_str(),
                            SolClock::getInstance().getEpochTime());
    telemetry_.logMetric(TelemetryField::METRIC_SET_PLACEMARK, readable_->shortenedUuid.c_str(),
                         readable_->telemetryPlacemarkMetrics());
    return true;
}
