#include <system_error>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <cstring>
#include <iterator>

#include <ggmlutil/EngineFiles.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

namespace {

    struct TemporaryDirectory {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("internal-tests-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        TemporaryDirectory() {
            std::filesystem::create_directories(path);
        }
        ~TemporaryDirectory() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
        std::filesystem::path write(const std::string &name, const std::string &text) {
            const auto result = path / name;
            std::ofstream stream(result, std::ios::binary);
            stream << text;
            BOOST_REQUIRE(stream.good());
            return result;
        }
    };

}

BOOST_AUTO_TEST_CASE(scratch_directories_are_distinct_and_float_wav_keeps_samples) {
    auto first = otter::ggml::makeScratchDirectory("otter-class-tests");
    auto second = otter::ggml::makeScratchDirectory("otter-class-tests");
    BOOST_REQUIRE(first);
    BOOST_REQUIRE(second);
    const auto firstPath = first.take();
    const auto secondPath = second.take();
    BOOST_CHECK(firstPath != secondPath);
    BOOST_CHECK(std::filesystem::is_directory(firstPath));
    const std::vector<float> samples{-0.5f, 0, 0.5f};
    const auto wave = firstPath / "audio.wav";
    auto written = otter::ggml::writeWav(wave, samples, 16000);
    otter::ggml::removeScratchDirectory(secondPath);
    BOOST_REQUIRE(written);
    std::ifstream stream(wave, std::ios::binary);
    const std::vector<char> bytes((std::istreambuf_iterator<char>(stream)), {});
    BOOST_REQUIRE_EQUAL(bytes.size(), 44u + samples.size() * sizeof(float));
    BOOST_CHECK_EQUAL(std::string(bytes.data(), 4), "RIFF");
    BOOST_CHECK_EQUAL(std::string(bytes.data() + 8, 4), "WAVE");
    BOOST_CHECK_EQUAL(
        std::memcmp(bytes.data() + 44, samples.data(), samples.size() * sizeof(float)), 0);
    stream.close();
    otter::ggml::removeScratchDirectory(firstPath);
    BOOST_CHECK(!std::filesystem::exists(firstPath));
    BOOST_CHECK(!std::filesystem::exists(secondPath));
    otter::ggml::removeScratchDirectory(firstPath);
}

BOOST_AUTO_TEST_CASE(write_failures_are_reported) {
    TemporaryDirectory temporary;
    auto invalid = otter::ggml::writeWav(temporary.path / "absent" / "audio.wav", {1}, 16000);
    BOOST_REQUIRE(!invalid);
    BOOST_CHECK(invalid.error().code() == srt::Error::FileNotOpen);
}

BOOST_AUTO_TEST_CASE(invalid_wav_arguments_are_reported) {
    TemporaryDirectory temporary;
    auto zeroRate = otter::ggml::writeWav(temporary.path / "zero-rate.wav", {1.0f}, 0);
    BOOST_REQUIRE(!zeroRate);
    BOOST_CHECK(zeroRate.error().code() == srt::Error::InvalidArgument);
    auto hugeRate = otter::ggml::writeWav(temporary.path / "huge-rate.wav", {1.0f}, 2097152000);
    BOOST_REQUIRE(!hugeRate);
    BOOST_CHECK(hugeRate.error().code() == srt::Error::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(float_wav_writes_to_a_non_ascii_path) {
    TemporaryDirectory temporary;
#ifdef _WIN32
    const auto directory = temporary.path / L"otter-\u6d4b\u8bd5";
    const auto wave = directory / L"audio-\u6d4b.wav";
#else
    const auto directory = temporary.path / "otter-\xE6\xB5\x8B\xE8\xAF\x95";
    const auto wave = directory / "audio-\xE6\xB5\x8B.wav";
#endif
    std::filesystem::create_directories(directory);
    const std::vector<float> samples{-0.25f, 0.25f};
    auto written = otter::ggml::writeWav(wave, samples, 16000);
    const bool ok = static_cast<bool>(written);
    const std::string failure = ok ? std::string() : written.error().toString();
    BOOST_REQUIRE_MESSAGE(ok, failure);
    BOOST_CHECK(std::filesystem::is_regular_file(wave));
}
