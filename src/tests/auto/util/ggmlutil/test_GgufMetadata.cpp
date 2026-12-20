#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include <ggmlutil/GgufMetadata.h>

#include "util/ggmlutil/GgufTestWriter.h"

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

namespace {

    struct TemporaryDirectory {
        std::filesystem::path path =
            std::filesystem::temp_directory_path() /
            ("otter-gguf-tests-" +
             std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        TemporaryDirectory() {
            std::filesystem::create_directories(path);
        }
        ~TemporaryDirectory() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    };

    std::string why(const srt::Expected<otter::ggml::GgufMetadata> &metadata) {
        return metadata ? std::string() : metadata.error().toString();
    }

}

BOOST_AUTO_TEST_CASE(metadata_values_are_read_without_tensors) {
    TemporaryDirectory temporary;
    otter::test::GgufTestFile writer;
    writer.setInt32("game.inference.audio_sample_rate", 44100);
    writer.setFloat32("tifa.features.hop_size", 480);
    writer.setString("tifa.vocab.json", R"({"symbols":{"zh/a":0}})");
    writer.setBool("game.model.use_languages", true);
    writer.setStringArray("general.tags", {"one", "two"});
    writer.setInt32("after.array", 7);
    const auto path = temporary.path / "model.gguf";
    BOOST_REQUIRE(writer.write(path));

    auto metadata = otter::ggml::GgufMetadata::read(path);
    BOOST_REQUIRE_MESSAGE(metadata, why(metadata));
    BOOST_CHECK(metadata->contains("game.inference.audio_sample_rate"));
    BOOST_REQUIRE(!metadata->contains("game.inference.missing"));

    auto rate = metadata->integer("game.inference.audio_sample_rate");
    BOOST_REQUIRE(rate);
    BOOST_CHECK_EQUAL(*rate, 44100);

    auto number = metadata->number("tifa.features.hop_size");
    BOOST_REQUIRE(number);
    BOOST_CHECK_CLOSE(*number, 480.0, 1e-9);
    auto notInteger = metadata->integer("tifa.features.hop_size");
    BOOST_REQUIRE(!notInteger);
    BOOST_CHECK(notInteger.error().code() == srt::Error::InvalidFormat);

    auto vocabulary = metadata->string("tifa.vocab.json");
    BOOST_REQUIRE(vocabulary);
    BOOST_CHECK_EQUAL(*vocabulary, R"({"symbols":{"zh/a":0}})");

    auto array = metadata->integer("general.tags");
    BOOST_REQUIRE(!array);
    BOOST_CHECK(array.error().code() == srt::Error::InvalidFormat);

    auto afterArray = metadata->integer("after.array");
    BOOST_REQUIRE(afterArray);
    BOOST_CHECK_EQUAL(*afterArray, 7);
}

BOOST_AUTO_TEST_CASE(metadata_reader_rejects_files_it_cannot_read) {
    TemporaryDirectory temporary;
    const auto path = temporary.path / "model.gguf";
    {
        std::ofstream out(path, std::ios::binary);
        out << "not a GGUF file";
    }
    auto notGguf = otter::ggml::GgufMetadata::read(path);
    BOOST_REQUIRE(!notGguf);
    BOOST_CHECK(notGguf.error().code() == srt::Error::InvalidFormat);

    otter::test::GgufTestFile writer;
    writer.setInt32("key", 1);
    BOOST_REQUIRE(writer.write(path, 1));
    auto oldVersion = otter::ggml::GgufMetadata::read(path);
    BOOST_REQUIRE(!oldVersion);
    BOOST_CHECK(oldVersion.error().code() == srt::Error::InvalidFormat);

    {
        std::ofstream out(path, std::ios::binary);
        const char bytes[] = {'G', 'G', 'U', 'F', 3, 0, 0, 0, 0, 0, 0, 0,
                              0,   0,   0,   0,   1, 0, 0, 0, 0, 0, 0, 0};
        out.write(bytes, sizeof(bytes));
    }
    auto truncated = otter::ggml::GgufMetadata::read(path);
    BOOST_REQUIRE(!truncated);
    BOOST_CHECK(truncated.error().code() == srt::Error::InvalidFormat);

    auto missing = otter::ggml::GgufMetadata::read(temporary.path / "absent.gguf");
    BOOST_REQUIRE(!missing);
    BOOST_CHECK(missing.error().code() == srt::Error::FileNotOpen);
}
