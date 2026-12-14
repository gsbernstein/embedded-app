#include <catch_amalgamated.hpp>
#include <memory>
#include <vector>

#define protected public
#define private public
#include "Displays/DisplayEinkET013TT1.hpp"
#include "UI/Menu/MenuItemSingleLine.hpp"
#include "UI/Menu/MenuScreen.hpp"
#undef protected
#undef private

TEST_CASE("Menu screens use PARTIAL refreshes and honor partial refresh limits", "[display]") {
    class MenuUpdateRecorder : public DisplayEinkET013TT1 {
    public:
        std::vector<UpdateType> updates;

        void updateDisplay(UpdateType type = UNSPECIFIED, bool clear = true, int vcom = 0,
                           UpdateType altType = UNSPECIFIED, ScreenSide eye = ScreenSide::Both,
                           SolRect rect = SolRect::zero()) override {
            updates.push_back(type);
            DisplayEinkET013TT1::updateDisplay(type, clear, vcom, altType, eye, rect);
        }
    };

    auto display = std::make_shared<MenuUpdateRecorder>();
    display->setSkipWaveform(true);
    display->setSkipSignalling(true);
    REQUIRE(display->setup());
    REQUIRE(display->maxPartialRefreshes() == DisplaySystem::DEFAULT_MAX_PARTIAL_REFRESHES);

    MenuScreen menu(*display, "Test Menu");
    menu.addMenuItem(std::make_shared<MenuItemSingleLine>("Item 1", []() {}));
    menu.addMenuItem(std::make_shared<MenuItemSingleLine>("Item 2", []() {}));

    menu.render(*display);
    REQUIRE(display->updates ==
            std::vector<DisplaySystem::UpdateType>{DisplaySystem::UpdateType::PARTIAL,
                                                   DisplaySystem::UpdateType::FAST_INDICATOR});

    display->updates.clear();
    menu.processCommand(RemoteCommand::DOWN);
    menu.render(*display);
    REQUIRE(display->updates ==
            std::vector<DisplaySystem::UpdateType>{DisplaySystem::UpdateType::FAST_INDICATOR});

    display->updateDisplay(DisplaySystem::UpdateType::FULL);
    REQUIRE(display->numPartials_ == 0);

    for (int i = 0; i < 50; ++i) {
        display->updateDisplay(DisplaySystem::UpdateType::PARTIAL);
    }
    REQUIRE(display->numPartials_ == 50);

    // 51st partial exceeds default limit of 50 and triggers a full refresh reset.
    display->updateDisplay(DisplaySystem::UpdateType::PARTIAL);
    REQUIRE(display->numPartials_ == 0);

    display->setMaxPartialRefreshes(10);
    REQUIRE(display->maxPartialRefreshes() == 10);

    for (int i = 0; i < 10; ++i) {
        display->updateDisplay(DisplaySystem::UpdateType::PARTIAL);
    }
    REQUIRE(display->numPartials_ == 10);

    // 11th partial exceeds configured limit of 10 and triggers a full refresh reset.
    display->updateDisplay(DisplaySystem::UpdateType::PARTIAL);
    REQUIRE(display->numPartials_ == 0);
}
