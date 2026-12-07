// The Tempo contract: the exports that a declaration may carry, read from a declaration rather
// than from a provider, and the payload types that a host and a provider exchange.

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <synthrt/Core/PackageHandle.h>
#include <synthrt/Core/SynthUnit.h>
#include <synthrt/SVS/InferenceContrib.h>

#include <otter/Api/Tempo/1/TempoApiL1.h>

#include "TestSupport.h"

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

namespace {

    namespace fs = std::filesystem;
    namespace TempoApi = otter::Api::Tempo::L1;

    // Writes a tempo package whose exports hold \a extra members beside the sample rate into a
    // directory of its own under the system's temporary directory, and returns the package.
    fs::path writeTempo(const std::string &name, const std::string &extra) {
        const auto root = fs::temp_directory_path() / "otter-test-tempo" / name;
        fs::remove_all(root);
        fs::create_directories(root / "inferences" / "tempo");
        std::ofstream(root / "desc.json")
            << R"({"$version": "1.0", "id": "otter/test-)" << name
            << R"(", "version": "1.0.0.0", "runtimeLevel": 1, "contributions": {"inference": )"
            << R"([{"id": "tempo", "path": "./inferences/tempo/inference.json"}]}})";
        std::ofstream(root / "inferences" / "tempo" / "inference.json")
            << R"({"interface": "org.openvpi.otter.inference.Tempo", "level": 1, "variant": )"
            << R"("stub", "name": "Tempo", "exports": {)" << extra << "}}";
        return root;
    }

    // Reads the exports of the package written by writeTempo, or the error that the read reports.
    srt::Expected<std::unique_ptr<TempoApi::Exports>> read(const fs::path &package) {
        srt::SynthUnit unit;
        auto opened = unit.openPackage(package, srt::SynthUnit::DataOnly);
        if (!opened) {
            return opened.takeError();
        }
        auto handle = opened.take();
        auto spec = handle.contribution(srt::InferenceCategory::NAME, "tempo");
        if (spec == nullptr) {
            return srt::Error(srt::Error::InvalidFormat, "the package declares no tempo module");
        }
        return TempoApi::Exports::read(*spec);
    }

}

BOOST_AUTO_TEST_SUITE(test_TempoExports)

// The audio format is the part of a declaration that a host reads before it prepares any audio, so
// the reader that every variant shares reads it without a provider.
BOOST_AUTO_TEST_CASE(test_TempoExports_ReadsTheDeclaredFormat) {
    auto exports = read(writeTempo(
        "format", R"("sampleRate": 22050, "channelCount": 2, "maxSegmentDuration": 30)"));
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(exports), otter::test::why(exports));
    auto schema = exports.take();
    BOOST_CHECK_EQUAL(schema->sampleRate, 22050);
    BOOST_CHECK_EQUAL(schema->channelCount, 2);
    BOOST_CHECK_EQUAL(schema->maxSegmentDuration, 30);
}

// The defaults keep a host written before a field existed working: only the sample rate is
// required, and the absent fields take the values the contract documents.
BOOST_AUTO_TEST_CASE(test_TempoExports_DefaultsTheOptionalMembers) {
    auto exports = read(writeTempo("defaults", R"("sampleRate": 16000)"));
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(exports), otter::test::why(exports));
    auto schema = exports.take();
    BOOST_CHECK_EQUAL(schema->channelCount, 1);
    BOOST_CHECK_EQUAL(schema->maxSegmentDuration, 0);
}

BOOST_AUTO_TEST_CASE(test_TempoExports_RefusesAMissingSampleRate) {
    auto exports = read(writeTempo("missing-rate", R"("channelCount": 1)"));
    BOOST_REQUIRE(!exports);
    BOOST_CHECK(exports.error().code() == srt::Error::InvalidFormat);
    BOOST_CHECK(exports.error().message().find("sampleRate") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(test_TempoExports_RefusesAnUnknownKey) {
    auto exports = read(writeTempo("unknown-key", R"("sampleRate": 22050, "fps": 50)"));
    BOOST_REQUIRE(!exports);
    BOOST_CHECK(exports.error().code() == srt::Error::InvalidFormat);
}

BOOST_AUTO_TEST_CASE(test_TempoExports_RefusesANonPositiveSampleRate) {
    auto exports = read(writeTempo("zero-rate", R"("sampleRate": 0)"));
    BOOST_REQUIRE(!exports);
    BOOST_CHECK(exports.error().code() == srt::Error::InvalidFormat);
}

// The payloads carry the contract identity, and the result starts empty so that a provider which
// assigns nothing reports no tempo rather than an arbitrary one.
BOOST_AUTO_TEST_CASE(test_TempoPayloads_CarryTheContract) {
    BOOST_CHECK_EQUAL(TempoApi::Contract.interfaceId(), "org.openvpi.otter.inference.Tempo");
    BOOST_CHECK_EQUAL(TempoApi::Contract.level(), 1);

    TempoApi::StartInput input;
    BOOST_CHECK_EQUAL(input.contract().interfaceId(), TempoApi::Contract.interfaceId());

    TempoApi::Result result;
    BOOST_CHECK_EQUAL(result.contract().interfaceId(), TempoApi::Contract.interfaceId());
    BOOST_CHECK_EQUAL(result.bpm, 0);
    BOOST_CHECK(result.beats.empty());
    BOOST_CHECK(result.downbeats.empty());
}

BOOST_AUTO_TEST_SUITE_END()
