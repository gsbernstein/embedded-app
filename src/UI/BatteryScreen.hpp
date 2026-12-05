#pragma once

#include <Renderer/Renderer.hpp>

#include "Misc/Battery.hpp"
#include "Storage/PreferencesStore.hpp"
#include "UI/Components/ArrowLabelView.hpp"
#include "UI/Components/EinkView.hpp"
#include "UI/Components/SingleLineTextView.hpp"
#include "UI/Menu/MenuView.hpp"
#include "UI/Screen.hpp"

class BatteryScreen : public Screen, public EinkView {
public:
    BatteryScreen(DisplaySystem &display, PreferencesStore &prefs, Battery &battery);

    auto layout(LayoutContext &context, SolSize size) -> SolSize override;
    void drawInRect(SolRect rect) override;

    void render(DisplaySystem &display) override;
    void processCommand(RemoteCommand command) override;

protected:
    void updateStatusText();
    void moveSelection(int delta);

    PreferencesStore &prefs_;
    Battery &battery_;
    ArrowLabelView backLabelView_;
    SingleLineTextView batteryStatusView_;
    SingleLineTextView combinedTempView_;
    SingleLineTextView pageTurnerStatusView_;
    MenuView menuView_;
    uint16_t leftTemp_{0};
    uint16_t rightTemp_{0};
};
