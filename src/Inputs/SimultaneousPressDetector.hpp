#pragma once

#include <cstdint>
#include <functional>
#include <mutex>

#ifndef SIMULATOR
#include <freertos/FreeRTOS.h>
#include <freertos/timers.h>
#endif

#include "Inputs/RemoteInput.hpp"
#include "Misc/Platform.hpp"

// Some remotes (e.g. PageTurner build 0.4.x) send Left+Right as two separate
// press events instead of a combined multi-button code, so the screenshot
// shortcut can't rely on TT_MULTI_E_W/PT_MULTI_E_W arriving from the hardware.
//
// This detector holds the first Left/Right press of a potential chord for
// PRESS_WINDOW_MS:
//   - If the opposite button arrives within the window, it's a chord: both
//     presses are consumed and SCREENSHOT is emitted once, so no stray
//     navigation event sneaks in ahead of the screenshot.
//   - If the window expires with no partner, the held press is delivered via
//     the held-press callback — the standard chord-key debounce tax on
//     single presses.
//
// Remotes that do send a combined code keep working: SCREENSHOT passes through
// feed() untouched.
//
// feed() is safe to call from any thread; button events arrive on BLE threads.
// On device, a one-shot FreeRTOS timer (armed by feed()) drives the expiry
// flush; under SIMULATOR the timer plumbing is compiled out and tests drive
// flush() with synthetic timestamps.
class SimultaneousPressDetector {
public:
    // Two presses within this window of each other are treated as simultaneous.
    // True simultaneous presses arrive ~1ms apart over BLE (same connection
    // event); the window only needs to cover slight physical offsets, so keep
    // it tight — a long window makes single page turns feel laggy and turns
    // fast deliberate Left/Right sequences into accidental screenshots.
    static constexpr uint32_t PRESS_WINDOW_MS = 100;

    // Returns `command` unchanged for anything that isn't Left/Right.
    // Left/Right presses are held: returns RemoteCommand::NONE while held,
    // RemoteCommand::SCREENSHOT when a Left+Right chord completes, or the held
    // command when it is superseded by a same-button repeat or an expired hold.
    // When `enabled` is false, Left/Right pass through immediately without
    // holding, any previously held press is flushed via heldPressCallback_, and
    // RemoteCommand::SCREENSHOT is suppressed (returns RemoteCommand::NONE).
    auto feed(RemoteCommand command, uint32_t nowMs, bool enabled = true) -> RemoteCommand {
        if (!enabled || (command != RemoteCommand::LEFT && command != RemoteCommand::RIGHT)) {
            RemoteCommand held = RemoteCommand::NONE;
            std::function<void(RemoteCommand)> cb;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (heldCommand_ != RemoteCommand::NONE) {
                    held = heldCommand_;
                    heldCommand_ = RemoteCommand::NONE;
                    heldAtMs_ = 0;
                    cb = heldPressCallback_;
                }
            }
            if (held != RemoteCommand::NONE) {
#ifndef SIMULATOR
                cancelFlushTimer();
#endif
                if (cb != nullptr) {
                    cb(held);
                }
            }
            if (!enabled && command == RemoteCommand::SCREENSHOT) {
                return RemoteCommand::NONE;
            }
            return command;
        }
        RemoteCommand deliver = RemoteCommand::NONE;
#ifndef SIMULATOR
        bool shouldArmTimer = false;
#endif
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (heldCommand_ != RemoteCommand::NONE) {
                const bool isChord =
                    heldCommand_ != command && (nowMs - heldAtMs_) <= PRESS_WINDOW_MS;
                if (isChord) {
                    // Chord complete: consume both presses, emit SCREENSHOT once.
                    heldCommand_ = RemoteCommand::NONE;
                    heldAtMs_ = 0;
                    deliver = RemoteCommand::SCREENSHOT;
                } else {
                    // Same-button repeat or stale hold: deliver the press we
                    // were holding now, and start holding this one.
                    deliver = heldCommand_;
                }
            }
            if (deliver != RemoteCommand::SCREENSHOT) {
                heldCommand_ = command;
                heldAtMs_ = nowMs;
#ifndef SIMULATOR
                shouldArmTimer = true;
#endif
            }
        }
#ifndef SIMULATOR
        if (shouldArmTimer && !armFlushTimer()) {
            std::function<void(RemoteCommand)> cb;
            bool releaseHeld = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (heldCommand_ == command && heldAtMs_ == nowMs) {
                    heldCommand_ = RemoteCommand::NONE;
                    heldAtMs_ = 0;
                    releaseHeld = true;
                    cb = heldPressCallback_;
                }
            }
            if (releaseHeld) {
                if (deliver != RemoteCommand::NONE && cb != nullptr) {
                    cb(deliver);
                }
                deliver = command;
            }
        }
#endif
        return deliver;
    }

    // Returns the held press if its chord window has expired, else NONE.
    // The flush timer calls this on device; tests can drive it with synthetic
    // timestamps.
    auto flush(uint32_t nowMs) -> RemoteCommand {
        std::lock_guard<std::mutex> lock(mutex_);
        if (heldCommand_ == RemoteCommand::NONE) {
            return RemoteCommand::NONE;
        }
        if ((nowMs - heldAtMs_) < PRESS_WINDOW_MS) {
            return RemoteCommand::NONE;
        }
        auto expired = heldCommand_;
        heldCommand_ = RemoteCommand::NONE;
        heldAtMs_ = 0;
        return expired;
    }

    // Invoked with a held press once its chord window expires. Set by the
    // caller (main.cpp) to route it back into the UI queue. On device the
    // flush timer invokes it; without a timer (SIMULATOR) it is unused.
    void setHeldPressCallback(std::function<void(RemoteCommand)> callback) {
        std::lock_guard<std::mutex> lock(mutex_);
        heldPressCallback_ = std::move(callback);
    }

private:
#ifndef SIMULATOR
    auto armFlushTimer() -> bool {
        std::lock_guard<std::mutex> lock(timerMutex_);
        if (flushTimer_ == nullptr) {
            flushTimer_ = xTimerCreate("PressChord", pdMS_TO_TICKS(PRESS_WINDOW_MS), pdFALSE, this,
                                       flushTimerCallback);
        }
        if (flushTimer_ == nullptr) {
            return false;
        }
        xTimerStop(flushTimer_, 0);
        return xTimerStart(flushTimer_, 0) == pdPASS;
    }

    void cancelFlushTimer() {
        std::lock_guard<std::mutex> lock(timerMutex_);
        if (flushTimer_ != nullptr) {
            xTimerStop(flushTimer_, 0);
        }
    }

    static void flushTimerCallback(TimerHandle_t timer) {
        auto *self = static_cast<SimultaneousPressDetector *>(pvTimerGetTimerID(timer));
        const auto held = self->flush(static_cast<uint32_t>(Millis()));
        std::function<void(RemoteCommand)> cb;
        {
            std::lock_guard<std::mutex> lock(self->mutex_);
            cb = self->heldPressCallback_;
        }
        if (held != RemoteCommand::NONE && cb != nullptr) {
            cb(held);
        }
    }

    std::mutex timerMutex_;
    TimerHandle_t flushTimer_ = nullptr;
#endif

    std::mutex mutex_;
    std::function<void(RemoteCommand)> heldPressCallback_;
    RemoteCommand heldCommand_ = RemoteCommand::NONE;
    uint32_t heldAtMs_ = 0;
};