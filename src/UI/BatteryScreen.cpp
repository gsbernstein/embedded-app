#include "UI/BatteryScreen.hpp"

#include <StringUtil/StringUtil.hpp>

#if CONFIG_DISPLAY_EINKET013TT1
#include "Displays/DisplayEinkET013TT1.hpp"
#endif

#include "UI/Menu/MenuItemCheckable.hpp"
#include "sindarin-debug.h"

BatteryScreen::BatteryScreen(DisplaySystem &display, PreferencesStore &prefs, Battery &battery)
    : EinkView(display), prefs_(prefs), battery_(battery),
      backLabelView_(display, "Debug Settings"), batteryStatusView_(display, ""),
      combinedTempView_(display, ""), pageTurnerStatusView_(display, ""), menuView_(display),
      leftTemp_(99), rightTemp_(99) {

#if CONFIG_DISPLAY_EINKET013TT1
    auto *driver = (dynamic_cast<DisplayEinkET013TT1 *>(&display))->getDriver();
    leftTemp_ = driver->readTemperature(ScreenSide::Left);
    rightTemp_ = driver->readTemperature(ScreenSide::Right);
#endif

    menuView_.padding = 1;
    if (battery_.hasSingleDisconnectedBattery() ||
        prefs_.excludeDisconnectedBattery.get().value_or(false)) {
        menuView_.addMenuItem(std::make_shared<MenuItemCheckable>(
            "Exclude Disconnected Battery",
            [this]() {
            this->prefs_.excludeDisconnectedBattery.set(
                !this->prefs_.excludeDisconnectedBattery.get().value_or(false));
            this->firstLoad_ = true;
            this->setNeedsLayout();
            this->setNeedsRerender();
            },
            [this]() -> bool {
                return this->prefs_.excludeDisconnectedBattery.get().value_or(false);
            }));
    }

    updateStatusText();
}

void BatteryScreen::updateStatusText() {
    batteryStatusView_.setText(battery_.getBatteryLifeString());
    combinedTempView_.setText(StringFormat("Combined: %s  L: %dC  R: %dC",
                                           battery_.getBatteryPercentageOnlyString().c_str(),
                                           leftTemp_, rightTemp_));
    auto ptBatteryPct = PreferencesStore::lastPageTurnerBattery;
    auto ptBuild = prefs_.lastPageTurnerBuild.get().value_or("Unknown build");
    pageTurnerStatusView_.setText(
        StringFormat("Page Turner: %d%% (%s)", ptBatteryPct, ptBuild.c_str()));
}

auto BatteryScreen::layout(LayoutContext &context, SolSize size) -> SolSize {
    auto backRect = context.setViewFrame(backLabelView_, {{0, 0}, {size.width, 0}},
                                         LayoutOptionsSizeToFit | LayoutOptionsAlignLeft);

    int y = backRect.bottom() + 10;
    auto batteryRect =
        context.setViewFrame(batteryStatusView_, {{0, y}, {size.width, size.height - y}},
                             LayoutOptionsSizeToFit | LayoutOptionsAlignCenterHorizontal);

    y = batteryRect.bottom() + 4;
    auto combinedRect =
        context.setViewFrame(combinedTempView_, {{0, y}, {size.width, size.height - y}},
                             LayoutOptionsSizeToFit | LayoutOptionsAlignCenterHorizontal);

    y = combinedRect.bottom() + 4;
    auto ptRect =
        context.setViewFrame(pageTurnerStatusView_, {{0, y}, {size.width, size.height - y}},
                             LayoutOptionsSizeToFit | LayoutOptionsAlignCenterHorizontal);

    if (menuView_.getItemCount() > 0) {
        y = ptRect.bottom() + 12;
        context.setViewFrame(menuView_,
                             {{size.width / 8, y}, {size.width - size.width / 4, size.height - y}},
                             LayoutOptionsSizeToFitVertical | LayoutOptionsAlignCenterHorizontal);
    }

    return size;
}

void BatteryScreen::drawInRect(SolRect rect) {
    backLabelView_.draw();
    batteryStatusView_.draw();
    combinedTempView_.draw();
    pageTurnerStatusView_.draw();
    if (menuView_.getItemCount() > 0) {
        menuView_.draw();
    }
}

void BatteryScreen::moveSelection(int delta) {
    auto newPage = menuView_.moveSelection(delta);
    if (newPage) {
        firstLoad_ = true;
    }
    setNeedsRerender();
}

void BatteryScreen::render(DisplaySystem &display) {
    updateStatusText();
    setFrame(defaultFrameRect());
    draw();

    if (firstLoad_) {
        display.updateDisplay(DisplaySystem::UpdateType::FULL, false);
        firstLoad_ = false;
    }

    if (menuView_.getItemCount() > 0) {
        menuView_.drawFastElements();
    }
    display.updateDisplay(DisplaySystem::UpdateType::FAST_INDICATOR);
}

void BatteryScreen::processCommand(RemoteCommand command) {
    if (menuView_.getItemCount() == 0) {
        back();
        return;
    }

    switch (command) {
    case RemoteCommand::UP:
        moveSelection(-1);
        break;
    case RemoteCommand::DOWN:
        moveSelection(1);
        break;
    case RemoteCommand::ENTER:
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
    setNeedsLayout();
}
