#include "EngineFiles.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>

#include <stdcorelib/path.h>

#include <synthrt/Support/Error.h>

namespace otter::ggml {

    srt::Expected<void> writeWav(const std::filesystem::path &path,
                                 const std::vector<float> &samples, int sampleRate) {
        if (sampleRate <= 0 || static_cast<std::uint64_t>(sampleRate) >
                                   std::numeric_limits<std::uint32_t>::max() / sizeof(float)) {
            return srt::Error(srt::Error::InvalidArgument,
                              "the WAV sample rate is out of range: " + std::to_string(sampleRate));
        }
        if (samples.size() > (std::numeric_limits<std::uint32_t>::max() - 36) / sizeof(float)) {
            return srt::Error(srt::Error::InvalidArgument,
                              "the WAV payload is too large for its 32-bit size field: " +
                                  stdc::path::to_utf8(path));
        }
        const std::uint32_t dataBytes = static_cast<std::uint32_t>(samples.size() * sizeof(float));
        const std::uint32_t rate = static_cast<std::uint32_t>(sampleRate);
        struct {
            char riff[4];
            std::uint32_t riffSize;
            char wave[4];
            char fmt[4];
            std::uint32_t fmtSize;
            std::uint16_t format;
            std::uint16_t channels;
            std::uint32_t sampleRate;
            std::uint32_t byteRate;
            std::uint16_t blockAlign;
            std::uint16_t bits;
            char data[4];
            std::uint32_t dataSize;
        } header{};
        std::memcpy(header.riff, "RIFF", 4);
        header.riffSize = 36 + dataBytes;
        std::memcpy(header.wave, "WAVE", 4);
        std::memcpy(header.fmt, "fmt ", 4);
        header.fmtSize = 16;
        header.format = 3; // IEEE float
        header.channels = 1;
        header.sampleRate = rate;
        header.byteRate = rate * sizeof(float);
        header.blockAlign = sizeof(float);
        header.bits = 32;
        std::memcpy(header.data, "data", 4);
        header.dataSize = dataBytes;
        std::ofstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return srt::Error(srt::Error::FileNotOpen, "cannot write " + stdc::path::to_utf8(path));
        }
        file.write(reinterpret_cast<const char *>(&header), sizeof(header));
        if (!samples.empty()) {
            file.write(reinterpret_cast<const char *>(samples.data()),
                       static_cast<std::streamsize>(samples.size() * sizeof(float)));
        }
        file.close();
        if (!file) {
            return srt::Error(srt::Error::FileNotOpen, "cannot write " + stdc::path::to_utf8(path));
        }
        return srt::Expected<void>();
    }

    srt::Expected<std::filesystem::path> makeScratchDirectory(const std::string &name) {
        static std::atomic<unsigned long long> counter{0};
        std::error_code error;
        const auto temporary = std::filesystem::temp_directory_path(error);
        if (error) {
            return srt::Error(srt::Error::FileNotOpen,
                              "cannot locate the temporary directory: " + error.message());
        }
        const auto root = temporary / name;
        std::filesystem::create_directories(root, error);
        if (error) {
            return srt::Error(srt::Error::FileNotOpen, "cannot create the scratch directory " +
                                                           stdc::path::to_utf8(root) + ": " +
                                                           error.message());
        }
        // create_directory answers true only when this call created the directory. An existing
        // directory with the candidate name belongs to someone else, so the candidate is
        // abandoned rather than reused.
        for (int attempt = 0; attempt < 64; ++attempt) {
            const unsigned long long unique =
                static_cast<unsigned long long>(
                    std::chrono::steady_clock::now().time_since_epoch().count()) *
                    31 +
                counter.fetch_add(1);
            const auto candidate = root / std::to_string(unique);
            error.clear();
            if (std::filesystem::create_directory(candidate, error)) {
                return candidate;
            }
            if (error) {
                return srt::Error(srt::Error::FileNotOpen, "cannot create the scratch directory " +
                                                               stdc::path::to_utf8(candidate) +
                                                               ": " + error.message());
            }
        }
        return srt::Error(srt::Error::FileNotOpen,
                          "cannot create a unique scratch directory under " +
                              stdc::path::to_utf8(root));
    }

    void removeScratchDirectory(const std::filesystem::path &path) {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }

}
