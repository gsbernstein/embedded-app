#pragma once

#include <Spiram/Allocator.hpp>
#include <Spiram/Vector.hpp>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

class DirectCommand;
class DisplaySystem;
class FileSystem;

class ScreenshotStore {
public:
    static constexpr const char *SCREENSHOTS_DIR = "/screenshots";
    static constexpr size_t MAX_SCREENSHOTS = 100;

    struct Entry {
        std::string name;
        size_t size = 0;
    };

    using CaptureCallback = std::function<bool(std::string *savedFilename, size_t *savedSize)>;

    explicit ScreenshotStore(FileSystem &fileSystem) : fileSystem_(fileSystem) {}
    ScreenshotStore(const ScreenshotStore &) = delete;
    auto operator=(const ScreenshotStore &) -> ScreenshotStore & = delete;

    // Validates that `name` is a flat `.png` filename with safe characters `[A-Za-z0-9._-]`,
    // no path separators, no leading dot, and no `..`.
    static auto isValidFilename(const std::string &name) -> bool;

    // Encodes an 8-bit grayscale pixel buffer (row-major, 1 byte/pixel) into PNG bytes.
    static auto encodeGrayscaleToPng(const uint8_t *pixels, uint16_t width, uint16_t height,
                                     SpiramVector<uint8_t> &outPng) -> bool;

    // Captures the currently displayed screen to `/screenshots/<name>.png`.
    // Every screenshot gets a monotonic sequence prefix (`shot-NNNN-YYYYMMDD-HHMMSS.png`
    // when `timestamp > 1000000000`, or `shot-NNNN.png` otherwise) tracked via `.seq`.
    auto capture(const DisplaySystem &display, std::string *savedFilename = nullptr,
                 time_t timestamp = 0, size_t *savedSize = nullptr) -> bool;

    // Returns stored screenshots sorted newest first.
    [[nodiscard]] auto list() const -> std::vector<Entry>;
    auto read(const std::string &name, SpiramVector<uint8_t> &outData) const -> bool;
    auto remove(const std::string &name) -> bool;
    auto removeAll() -> size_t;
    [[nodiscard]] auto count() const -> size_t;

    // Registers SCREENSHOTS LIST / GET / DEL / CLEAR / CAPTURE on the USB serial control port.
    void registerCommands(DirectCommand &directCommand, CaptureCallback captureFn = nullptr);

private:
    FileSystem &fileSystem_;
    mutable std::mutex mutex_;

    [[nodiscard]] auto listPngNamesLocked() const -> std::vector<std::string>;
    [[nodiscard]] auto readSequenceFileLocked() const -> unsigned long;
    void writeSequenceFileLocked(unsigned long seq) const;
    [[nodiscard]] auto nextSequenceLocked() const -> unsigned long;
    void pruneOldestLocked(size_t keepLimit, const std::string &protectedName = "");
};
