#include "ScreenshotStore.hpp"

#include <Spiram/Memory.hpp>
#include <StringUtil/StringUtil.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mbedtls/base64.h>
#include <memory>
#include <miniz/miniz.h>

#include "Displays/DisplaySystem.hpp"
#include "Misc/Crypto.hpp"
#include "Misc/DirectCommand.hpp"
#include "Storage/FileSystem.hpp"
#include "sindarin-debug.h"

namespace {

constexpr const char *TEMP_CAPTURE_FILENAME = ".capture.tmp";
constexpr const char *SEQ_FILENAME = ".seq";
constexpr size_t MAX_FILENAME_LENGTH = 64;
constexpr size_t SERIAL_RAW_CHUNK_SIZE = 512;

auto trimWhitespace(const std::string &input) -> std::string {
    size_t start = 0;
    while (start < input.size() && std::isspace(static_cast<unsigned char>(input[start])) != 0) {
        start++;
    }
    size_t end = input.size();
    while (end > start && std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
        end--;
    }
    return input.substr(start, end - start);
}

auto filenameStem(const std::string &name) -> std::string {
    if (name.size() > 4 && HasSuffix(name, ".png")) {
        return name.substr(0, name.size() - 4);
    }
    return name;
}

auto parseSequenceNumber(const std::string &name, unsigned long &outNum) -> bool {
    if (!HasPrefix(name.c_str(), "shot-") || !HasSuffix(name, ".png")) {
        return false;
    }
    size_t i = 5;
    unsigned long value = 0;
    while (i < name.size() && std::isdigit(static_cast<unsigned char>(name[i])) != 0) {
        value = value * 10 + static_cast<unsigned long>(name[i] - '0');
        i++;
    }
    if (i == 5 || i >= name.size() || (name[i] != '-' && name[i] != '.')) {
        return false;
    }
    outNum = value;
    return true;
}

auto isOlderScreenshot(const std::string &a, const std::string &b) -> bool {
    unsigned long seqA = 0;
    unsigned long seqB = 0;
    const bool hasSeqA = parseSequenceNumber(a, seqA);
    const bool hasSeqB = parseSequenceNumber(b, seqB);
    if (hasSeqA && hasSeqB) {
        if (seqA != seqB) {
            return seqA < seqB;
        }
        return filenameStem(a) < filenameStem(b);
    }
    if (hasSeqA != hasSeqB) {
        return hasSeqB;
    }
    return filenameStem(a) < filenameStem(b);
}

auto formatFilename(unsigned long seq, time_t timestamp) -> std::string {
    if (timestamp > 1000000000) {
        struct tm timeinfo {};
        if (localtime_r(&timestamp, &timeinfo) != nullptr) {
            char base[32] = {};
            if (std::strftime(base, sizeof(base), "%Y%m%d-%H%M%S", &timeinfo) > 0) {
                return StringFormat("shot-%04lu-%s.png", seq, base);
            }
        }
    }
    return StringFormat("shot-%04lu.png", seq);
}

} // namespace

auto ScreenshotStore::isValidFilename(const std::string &name) -> bool {
    if (name.empty() || name.size() > MAX_FILENAME_LENGTH || name.front() == '.') {
        return false;
    }
    if (!HasSuffix(name, ".png") || name.find("..") != std::string::npos) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](unsigned char c) {
        return std::isalnum(c) != 0 || c == '.' || c == '_' || c == '-';
    });
}

auto ScreenshotStore::encodeGrayscaleToPng(const uint8_t *pixels, uint16_t width, uint16_t height,
                                           SpiramVector<uint8_t> &outPng) -> bool {
    if (pixels == nullptr || width == 0 || height == 0) {
        return false;
    }

    // miniz is configured with MINIZ_NO_MALLOC, so allocate tdefl_compressor in SPIRAM and
    // stream compressed scanlines directly into outPng.
    std::unique_ptr<tdefl_compressor, CustomDeleter<tdefl_compressor>> comp(
        static_cast<tdefl_compressor *>(SpiramMalloc(sizeof(tdefl_compressor))),
        CustomDeleter<tdefl_compressor>(&SpiramFree));
    if (!comp) {
        return false;
    }

    uint8_t header[41] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, // PNG signature
        0x00, 0x00, 0x00, 0x0D,                         // IHDR length (13)
        0x49, 0x48, 0x44, 0x52,                         // "IHDR"
        0x00, 0x00, 0x00, 0x00,                         // width
        0x00, 0x00, 0x00, 0x00,                         // height
        0x08,                                           // bit depth: 8
        0x00,                                           // color type: grayscale
        0x00, 0x00, 0x00,                               // compression, filter, interlace
        0x00, 0x00, 0x00, 0x00,                         // IHDR CRC-32
        0x00, 0x00, 0x00, 0x00,                         // IDAT length
        0x49, 0x44, 0x41, 0x54,                         // "IDAT"
    };
    header[18] = static_cast<uint8_t>((width >> 8) & 0xFFU);
    header[19] = static_cast<uint8_t>(width & 0xFFU);
    header[22] = static_cast<uint8_t>((height >> 8) & 0xFFU);
    header[23] = static_cast<uint8_t>(height & 0xFFU);

    const auto ihdrCrc = static_cast<mz_uint32>(mz2_crc32(MZ_CRC32_INIT, header + 12, 17));
    header[29] = static_cast<uint8_t>((ihdrCrc >> 24) & 0xFFU);
    header[30] = static_cast<uint8_t>((ihdrCrc >> 16) & 0xFFU);
    header[31] = static_cast<uint8_t>((ihdrCrc >> 8) & 0xFFU);
    header[32] = static_cast<uint8_t>(ihdrCrc & 0xFFU);

    outPng.clear();
    outPng.reserve(57 + (1 + static_cast<size_t>(width)) * height);
    outPng.assign(header, header + sizeof(header));

    auto putBuffer = [](const void *buf, int len, void *user) -> mz_bool {
        if (buf == nullptr || len < 0 || user == nullptr) {
            return MZ_FALSE;
        }
        auto *dst = static_cast<SpiramVector<uint8_t> *>(user);
        const auto *bytes = static_cast<const uint8_t *>(buf);
        dst->insert(dst->end(), bytes, bytes + len);
        return MZ_TRUE;
    };

    static constexpr int deflateFlags = 32 | TDEFL_WRITE_ZLIB_HEADER;
    if (tdefl_init(comp.get(), putBuffer, &outPng, deflateFlags) != TDEFL_STATUS_OKAY) {
        outPng.clear();
        return false;
    }

    const uint8_t filterNone = 0;
    for (uint16_t y = 0; y < height; y++) {
        if (tdefl_compress_buffer(comp.get(), &filterNone, 1, TDEFL_NO_FLUSH) !=
                TDEFL_STATUS_OKAY ||
            tdefl_compress_buffer(comp.get(), pixels + static_cast<size_t>(y) * width, width,
                                  TDEFL_NO_FLUSH) != TDEFL_STATUS_OKAY) {
            outPng.clear();
            return false;
        }
    }
    if (tdefl_compress_buffer(comp.get(), nullptr, 0, TDEFL_FINISH) != TDEFL_STATUS_DONE) {
        outPng.clear();
        return false;
    }

    const size_t idatLen = outPng.size() - sizeof(header);
    outPng[33] = static_cast<uint8_t>((idatLen >> 24) & 0xFFU);
    outPng[34] = static_cast<uint8_t>((idatLen >> 16) & 0xFFU);
    outPng[35] = static_cast<uint8_t>((idatLen >> 8) & 0xFFU);
    outPng[36] = static_cast<uint8_t>(idatLen & 0xFFU);

    const auto idatCrc =
        static_cast<mz_uint32>(mz2_crc32(MZ_CRC32_INIT, outPng.data() + 37, idatLen + 4));
    const uint8_t trailer[16] = {
        static_cast<uint8_t>((idatCrc >> 24) & 0xFFU),
        static_cast<uint8_t>((idatCrc >> 16) & 0xFFU),
        static_cast<uint8_t>((idatCrc >> 8) & 0xFFU),
        static_cast<uint8_t>(idatCrc & 0xFFU),
        0x00,
        0x00,
        0x00,
        0x00, // IEND length (0)
        0x49,
        0x45,
        0x4E,
        0x44, // "IEND"
        0xAE,
        0x42,
        0x60,
        0x82, // IEND CRC-32
    };
    outPng.insert(outPng.end(), trailer, trailer + sizeof(trailer));
    return true;
}

auto ScreenshotStore::listPngNamesLocked() const -> std::vector<std::string> {
    std::vector<std::string> names;
    if (!fileSystem_.exists(SCREENSHOTS_DIR)) {
        return names;
    }
    FileList files;
    if (fileSystem_.listDir(SCREENSHOTS_DIR, files) < 0) {
        return names;
    }
    for (const auto &file : files) {
        if (isValidFilename(file)) {
            names.push_back(file);
        }
    }
    return names;
}

auto ScreenshotStore::readSequenceFileLocked() const -> unsigned long {
    const std::string seqPath = StringFormat("%s/%s", SCREENSHOTS_DIR, SEQ_FILENAME);
    if (!fileSystem_.exists(seqPath)) {
        return 0;
    }
    SFile file = fileSystem_.open(seqPath, FILE_READ);
    if (!file) {
        return 0;
    }
    char buf[32] = {};
    const size_t n = file.read(reinterpret_cast<uint8_t *>(buf), sizeof(buf) - 1);
    file.close();
    if (n == 0 || n == static_cast<size_t>(-1)) {
        return 0;
    }
    buf[n] = '\0';
    char *endPtr = nullptr;
    const unsigned long val = std::strtoul(buf, &endPtr, 10);
    if (endPtr == buf) {
        return 0;
    }
    return val;
}

void ScreenshotStore::writeSequenceFileLocked(unsigned long seq) const {
    const std::string seqPath = StringFormat("%s/%s", SCREENSHOTS_DIR, SEQ_FILENAME);
    SFile file = fileSystem_.open(seqPath, FILE_WRITE, true);
    if (!file) {
        log_w("Failed to open %s for writing", seqPath.c_str());
        return;
    }
    const std::string text = StringFormat("%lu\n", seq);
    const size_t written = file.write(reinterpret_cast<const uint8_t *>(text.data()), text.size());
    const int closeRes = file.close();
    if (written != text.size() || closeRes != 0) {
        log_w("Failed writing screenshot sequence file %s", seqPath.c_str());
    }
}

auto ScreenshotStore::nextSequenceLocked() const -> unsigned long {
    unsigned long maxNum = readSequenceFileLocked();
    for (const auto &name : listPngNamesLocked()) {
        unsigned long num = 0;
        if (parseSequenceNumber(name, num) && num > maxNum) {
            maxNum = num;
        }
    }
    return maxNum + 1;
}

void ScreenshotStore::pruneOldestLocked(size_t keepLimit, const std::string &protectedName) {
    auto names = listPngNamesLocked();
    if (names.size() <= keepLimit) {
        return;
    }
    std::sort(names.begin(), names.end(), isOlderScreenshot);
    size_t remaining = names.size();
    for (const auto &name : names) {
        if (remaining <= keepLimit) {
            break;
        }
        if (name == protectedName) {
            continue;
        }
        auto path = StringFormat("%s/%s", SCREENSHOTS_DIR, name.c_str());
        if (fileSystem_.remove(path)) {
            remaining--;
        } else {
            log_w("Failed to prune old screenshot %s", path.c_str());
        }
    }
}

auto ScreenshotStore::capture(const DisplaySystem &display, std::string *savedFilename,
                              time_t timestamp, size_t *savedSize) -> bool {
    SpiramVector<uint8_t> pixels;
    uint16_t width = 0;
    uint16_t height = 0;
    if (!display.copyCurrentScreenGrayscale(pixels, width, height)) {
        log_e("Display does not support screen capture");
        return false;
    }

    SpiramVector<uint8_t> pngBytes;
    if (!encodeGrayscaleToPng(pixels.data(), width, height, pngBytes)) {
        log_e("Failed to encode screenshot PNG");
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (!fileSystem_.createDir(SCREENSHOTS_DIR, true)) {
        log_e("Failed to create %s directory", SCREENSHOTS_DIR);
        return false;
    }

    const unsigned long seq = nextSequenceLocked();
    const std::string filename = formatFilename(seq, timestamp);
    if (filename.empty()) {
        log_e("Failed to allocate screenshot filename");
        return false;
    }

    const std::string tempPath = StringFormat("%s/%s", SCREENSHOTS_DIR, TEMP_CAPTURE_FILENAME);
    const std::string finalPath = StringFormat("%s/%s", SCREENSHOTS_DIR, filename.c_str());

    SFile file = fileSystem_.open(tempPath, FILE_WRITE, true);
    if (!file) {
        log_e("Failed to open %s for writing", tempPath.c_str());
        return false;
    }

    const size_t written = file.write(pngBytes.data(), pngBytes.size());
    const int closeRes = file.close();
    if (written != pngBytes.size() || closeRes != 0) {
        log_e("Failed writing screenshot %s (%zu/%zu)", tempPath.c_str(), written, pngBytes.size());
        fileSystem_.remove(tempPath);
        return false;
    }

    if (!fileSystem_.rename(tempPath, finalPath)) {
        log_e("Failed moving %s to %s", tempPath.c_str(), finalPath.c_str());
        fileSystem_.remove(tempPath);
        return false;
    }

    writeSequenceFileLocked(seq);

    if (MAX_SCREENSHOTS > 0) {
        pruneOldestLocked(MAX_SCREENSHOTS, filename);
    }

    log_i("Saved screenshot %s (%zu bytes)", finalPath.c_str(), pngBytes.size());
    if (savedFilename != nullptr) {
        *savedFilename = filename;
    }
    if (savedSize != nullptr) {
        *savedSize = pngBytes.size();
    }
    return true;
}

auto ScreenshotStore::list() const -> std::vector<Entry> {
    std::lock_guard<std::mutex> lock(mutex_);
    auto names = listPngNamesLocked();
    std::sort(names.begin(), names.end(),
              [](const std::string &a, const std::string &b) { return isOlderScreenshot(b, a); });

    std::vector<Entry> entries;
    entries.reserve(names.size());
    for (const auto &name : names) {
        const auto path = StringFormat("%s/%s", SCREENSHOTS_DIR, name.c_str());
        entries.push_back(Entry{.name = name, .size = fileSystem_.size(path)});
    }
    return entries;
}

auto ScreenshotStore::read(const std::string &name, SpiramVector<uint8_t> &outData) const -> bool {
    if (!isValidFilename(name)) {
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const std::string path = StringFormat("%s/%s", SCREENSHOTS_DIR, name.c_str());
    if (!fileSystem_.exists(path)) {
        return false;
    }
    SFile file = fileSystem_.open(path, FILE_READ);
    if (!file) {
        return false;
    }
    const size_t fileSize = file.size();
    if (fileSize == 0) {
        file.close();
        outData.clear();
        return false;
    }

    outData.resize(fileSize);
    size_t totalRead = 0;
    while (totalRead < fileSize) {
        const size_t chunk = file.read(outData.data() + totalRead, fileSize - totalRead);
        if (chunk == 0 || chunk == static_cast<size_t>(-1)) {
            break;
        }
        totalRead += chunk;
    }
    file.close();
    if (totalRead != fileSize) {
        outData.clear();
        return false;
    }
    return true;
}

auto ScreenshotStore::remove(const std::string &name) -> bool {
    if (!isValidFilename(name)) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::string path = StringFormat("%s/%s", SCREENSHOTS_DIR, name.c_str());
    if (!fileSystem_.exists(path)) {
        return false;
    }
    return fileSystem_.remove(path);
}

auto ScreenshotStore::removeAll() -> size_t {
    std::lock_guard<std::mutex> lock(mutex_);
    auto names = listPngNamesLocked();
    size_t deleted = 0;
    for (const auto &name : names) {
        if (fileSystem_.remove(StringFormat("%s/%s", SCREENSHOTS_DIR, name.c_str()))) {
            deleted++;
        }
    }
    const std::string tempPath = StringFormat("%s/%s", SCREENSHOTS_DIR, TEMP_CAPTURE_FILENAME);
    if (fileSystem_.exists(tempPath)) {
        fileSystem_.remove(tempPath);
    }
    return deleted;
}

auto ScreenshotStore::count() const -> size_t {
    std::lock_guard<std::mutex> lock(mutex_);
    return listPngNamesLocked().size();
}

void ScreenshotStore::registerCommands(DirectCommand &directCommand, CaptureCallback captureFn) {
    directCommand.addCommandHandler([this, captureFn = std::move(captureFn)](
                                        const std::string &command, const std::string &payload,
                                        const DirectCommand::TxLine &txLine) {
        if (command != "SCREENSHOTS") {
            return false;
        }

        const std::string trimmed = trimWhitespace(payload);
        std::string subcommand;
        std::string arg;
        const auto spacePos = trimmed.find(' ');
        if (spacePos != std::string::npos) {
            subcommand = trimmed.substr(0, spacePos);
            arg = trimWhitespace(trimmed.substr(spacePos + 1));
        } else {
            subcommand = trimmed;
        }
        std::transform(subcommand.begin(), subcommand.end(), subcommand.begin(),
                       [](unsigned char c) { return static_cast<char>(std::toupper(c)); });

        if (subcommand == "LIST") {
            auto entries = list();
            std::string response = "SCREENSHOTS LIST";
            for (const auto &entry : entries) {
                response += StringFormat(" %s:%zu", entry.name.c_str(), entry.size);
            }
            txLine(response);
            return true;
        }

        if (subcommand == "GET") {
            if (!isValidFilename(arg)) {
                txLine("SCREENSHOTS GET ERROR invalid_name");
                return true;
            }
            SpiramVector<uint8_t> data;
            if (!read(arg, data)) {
                txLine("SCREENSHOTS GET ERROR not_found");
                return true;
            }
            const std::string sha = CalculateBufferHash(data.data(), data.size());
            if (sha.empty()) {
                txLine("SCREENSHOTS GET ERROR hash_failed");
                return true;
            }
            txLine(StringFormat("SCREENSHOTS DATA_START %s %zu %s", arg.c_str(), data.size(),
                                sha.c_str()));

            unsigned char b64[704] = {};
            for (size_t offset = 0; offset < data.size(); offset += SERIAL_RAW_CHUNK_SIZE) {
                const size_t chunkLen = std::min(SERIAL_RAW_CHUNK_SIZE, data.size() - offset);
                size_t outLen = 0;
                if (mbedtls_base64_encode(b64, sizeof(b64), &outLen, data.data() + offset,
                                          chunkLen) != 0) {
                    txLine("SCREENSHOTS GET ERROR encode_failed");
                    return true;
                }
                txLine(StringFormat("SCREENSHOTS DATA %.*s", static_cast<int>(outLen),
                                    reinterpret_cast<const char *>(b64)));
            }
            txLine(StringFormat("SCREENSHOTS DATA_END %s", arg.c_str()));
            return true;
        }

        if (subcommand == "DEL") {
            if (!isValidFilename(arg)) {
                txLine("SCREENSHOTS DEL ERROR invalid_name");
                return true;
            }
            if (remove(arg)) {
                txLine(StringFormat("SCREENSHOTS DEL OK %s", arg.c_str()));
            } else {
                txLine("SCREENSHOTS DEL ERROR not_found");
            }
            return true;
        }

        if (subcommand == "CLEAR") {
            const size_t deleted = removeAll();
            txLine(StringFormat("SCREENSHOTS CLEAR OK %zu", deleted));
            return true;
        }

        if (subcommand == "CAPTURE") {
            if (!captureFn) {
                txLine("SCREENSHOTS CAPTURE ERROR unsupported");
                return true;
            }
            std::string savedName;
            size_t savedBytes = 0;
            if (captureFn(&savedName, &savedBytes)) {
                txLine(
                    StringFormat("SCREENSHOTS CAPTURE OK %s %zu", savedName.c_str(), savedBytes));
            } else {
                txLine("SCREENSHOTS CAPTURE ERROR failed");
            }
            return true;
        }

        txLine("SCREENSHOTS ERROR unknown_subcommand");
        return true;
    });
}
