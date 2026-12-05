#include <Defer/Defer.hpp>
#include <catch_amalgamated.hpp>
#include <filesystem>
#include <unistd.h>
#include <vector>

#include "DisplayUtil.hpp"
#include "Misc/Battery.hpp"
#include "Misc/Telemetry.hpp"
#include "Storage/PosixFileSystem.hpp"
#include "Storage/PreferencesStore.hpp"
#include "UI/BatteryScreen.hpp"

namespace {

class TestBattery : public Battery {
public:
    using Battery::Battery;

    void setMeasurements(float leftVoltage, bool leftConnected, float rightVoltage,
                         bool rightConnected) {
        leftConnected_ = leftConnected;
        if (leftConnected) {
            leftMeasurements_[0] = leftVoltage;
            leftMeasurementCount_ = 1;
            leftIndex_ = 1;
        } else {
            leftMeasurementCount_ = 0;
            leftIndex_ = 0;
        }

        rightConnected_ = rightConnected;
        if (rightConnected) {
            rightMeasurements_[0] = rightVoltage;
            rightMeasurementCount_ = 1;
            rightIndex_ = 1;
        } else {
            rightMeasurementCount_ = 0;
            rightIndex_ = 0;
        }
    }
};

auto voltageForPercent(float percent) -> float {
    return BATTERY_MIN_VOLTAGE + (percent / 100.0f) * (BATTERY_MAX_VOLTAGE - BATTERY_MIN_VOLTAGE);
}

} // namespace

TEST_CASE("Exclude disconnected battery preference affects percentage calculation", "[battery]") {
    std::filesystem::path tmpPath = std::filesystem::temp_directory_path();
    std::string tmpTemplate = tmpPath.string() + "/battery_test_XXXXXX";
    std::vector<char> tmpTemplateCStr(tmpTemplate.begin(), tmpTemplate.end());
    tmpTemplateCStr.push_back('\0');
    char *tmpDir = mkdtemp(tmpTemplateCStr.data());
    REQUIRE(tmpDir != nullptr);
    defer { std::filesystem::remove_all(tmpDir); };

    PreferencesStore prefs;
    prefs.begin((std::string(tmpDir) + "/prefs.ini").c_str());
    PreferencesStore::lastBatteryReport = 0;

    PosixFileSystem fs(tmpDir);
    Telemetry telemetry(fs, prefs);
    TestBattery battery(fs, prefs, telemetry);

    SECTION("Disconnected left battery averages in unless excluded") {
        battery.setMeasurements(0.0f, false, voltageForPercent(70.0f), true);

        REQUIRE(battery.hasSingleDisconnectedBattery());
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(35.0f).margin(0.5f));

        prefs.excludeDisconnectedBattery.set(true);
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(70.0f).margin(0.5f));
    }

    SECTION("Disconnected right battery averages in unless excluded") {
        battery.setMeasurements(voltageForPercent(70.0f), true, 0.0f, false);

        REQUIRE(battery.hasSingleDisconnectedBattery());
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(35.0f).margin(0.5f));

        prefs.excludeDisconnectedBattery.set(true);
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(70.0f).margin(0.5f));
    }

    SECTION("Both batteries connected with different levels are unaffected by exclusion") {
        battery.setMeasurements(voltageForPercent(40.0f), true, voltageForPercent(80.0f), true);

        REQUIRE_FALSE(battery.hasSingleDisconnectedBattery());
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(60.0f).margin(0.5f));

        prefs.excludeDisconnectedBattery.set(true);
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(60.0f).margin(0.5f));
    }

    SECTION("Both batteries disconnected falls back safely without dividing by zero") {
        battery.setMeasurements(0.0f, false, 0.0f, false);

        REQUIRE_FALSE(battery.hasSingleDisconnectedBattery());
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(90.0f));

        prefs.excludeDisconnectedBattery.set(true);
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(90.0f));

        PreferencesStore::lastBatteryReport = 65;
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(65.0f));
        PreferencesStore::lastBatteryReport = 0;
    }

    SECTION("BatteryScreen hides toggle when both batteries connected and setting off") {
        battery.setMeasurements(voltageForPercent(70.0f), true, voltageForPercent(70.0f), true);
        auto display = createDisplay();
        BatteryScreen screen(*display, prefs, battery);

        bool wentBack = false;
        screen.setBackCallback([&wentBack]() { wentBack = true; });

        screen.render(*display);
        screen.processCommand(RemoteCommand::ENTER);
        REQUIRE_FALSE(prefs.excludeDisconnectedBattery.get().value_or(false));
        REQUIRE(wentBack);
    }

    SECTION("BatteryScreen shows and toggles setting when one battery is disconnected") {
        battery.setMeasurements(0.0f, false, voltageForPercent(70.0f), true);
        auto display = createDisplay();
        BatteryScreen screen(*display, prefs, battery);

        bool wentBack = false;
        screen.setBackCallback([&wentBack]() { wentBack = true; });

        screen.render(*display);
        REQUIRE_FALSE(prefs.excludeDisconnectedBattery.get().value_or(false));

        // Toggle Exclude Disconnected Battery on
        screen.processCommand(RemoteCommand::ENTER);
        screen.render(*display);
        REQUIRE(prefs.excludeDisconnectedBattery.get().value_or(false));
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(70.0f).margin(0.5f));
        REQUIRE_FALSE(wentBack);

        // Toggle Exclude Disconnected Battery back off
        screen.processCommand(RemoteCommand::ENTER);
        screen.render(*display);
        REQUIRE_FALSE(prefs.excludeDisconnectedBattery.get().value_or(false));
        REQUIRE(battery.getBatteryPercentage() == Catch::Approx(35.0f).margin(0.5f));

        // Back command triggers callback
        screen.processCommand(RemoteCommand::BACK);
        REQUIRE(wentBack);
    }

    SECTION("Reading battery percentage before prefs.begin() does not poison cached bool flags") {
        std::string prefsPath = std::string(tmpDir) + "/pre_init_prefs.ini";
        {
            PreferencesStore initialPrefs;
            initialPrefs.begin(prefsPath.c_str());
            initialPrefs.alwaysShowBattery.set(true);
            initialPrefs.excludeDisconnectedBattery.set(true);
        }

        PreferencesStore unstartedPrefs;
        Telemetry telemetry2(fs, unstartedPrefs);
        TestBattery battery2(fs, unstartedPrefs, telemetry2);
        battery2.setMeasurements(0.0f, false, voltageForPercent(70.0f), true);

        REQUIRE_FALSE(unstartedPrefs.started());
        REQUIRE(battery2.getBatteryPercentage() == Catch::Approx(35.0f).margin(0.5f));

        unstartedPrefs.begin(prefsPath.c_str());
        REQUIRE(unstartedPrefs.started());
        REQUIRE(unstartedPrefs.alwaysShowBattery.get().value_or(false));
        REQUIRE(unstartedPrefs.excludeDisconnectedBattery.get().value_or(false));
        REQUIRE(battery2.getBatteryPercentage() == Catch::Approx(70.0f).margin(0.5f));
    }
}
