// The Key contract: the exports that a declaration may carry, read from a declaration rather than
// from a provider, and the payload types that a host and a provider exchange.

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <synthrt/Core/PackageHandle.h>
#include <synthrt/Core/SynthUnit.h>
#include <synthrt/SVS/InferenceContrib.h>

#include <otter/Api/Key/1/KeyApiL1.h>

#include "TestSupport.h"

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

namespace {

    namespace fs = std::filesystem;
    namespace KeyApi = otter::Api::Key::L1;

    // Writes a key package whose exports hold \a members into a directory of its own under the
    // system's temporary directory, and returns the package.
    fs::path writeKey(const std::string &name, const std::string &members) {
        const auto root = fs::temp_directory_path() / "otter-test-key" / name;
        fs::remove_all(root);
        fs::create_directories(root / "inferences" / "key");
        std::ofstream(root / "desc.json")
            << R"({"$version": "1.0", "id": "otter/test-)" << name
            << R"(", "version": "1.0.0.0", "runtimeLevel": 1, "contributions": {"inference": )"
            << R"([{"id": "key", "path": "./inferences/key/inference.json"}]}})";
        std::ofstream(root / "inferences" / "key" / "inference.json")
            << R"({"interface": "org.openvpi.otter.inference.Key", "level": 1, "variant": )"
            << R"("stub", "name": "Key", "exports": {)" << members << "}}";
        return root;
    }

    // Reads the exports of the package written by writeKey, or the error that the read reports.
    srt::Expected<std::unique_ptr<KeyApi::Exports>> read(const fs::path &package) {
        srt::SynthUnit unit;
        auto opened = unit.openPackage(package, srt::SynthUnit::DataOnly);
        if (!opened) {
            return opened.takeError();
        }
        auto handle = opened.take();
        auto spec = handle.contribution(srt::InferenceCategory::NAME, "key");
        if (spec == nullptr) {
            return srt::Error(srt::Error::InvalidFormat, "the package declares no key module");
        }
        return KeyApi::Exports::read(*spec);
    }

}

BOOST_AUTO_TEST_SUITE(test_KeyExports)

// The audio format is the part of a declaration that a host reads before it prepares any audio, so
// the reader that every variant shares reads it without a provider.
BOOST_AUTO_TEST_CASE(test_KeyExports_ReadsTheDeclaredFormat) {
    auto exports = read(writeKey(
        "format", R"("sampleRate": 22050, "channelCount": 2, "maxSegmentDuration": 30, "alternatives": 5)"));
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(exports), otter::test::why(exports));
    auto schema = exports.take();
    BOOST_CHECK_EQUAL(schema->sampleRate, 22050);
    BOOST_CHECK_EQUAL(schema->channelCount, 2);
    BOOST_CHECK_EQUAL(schema->maxSegmentDuration, 30);
    BOOST_CHECK_EQUAL(schema->alternatives, 5);
}

BOOST_AUTO_TEST_CASE(test_KeyExports_DefaultsTheOptionalMembers) {
    auto exports = read(writeKey("defaults", R"("sampleRate": 16000)"));
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(exports), otter::test::why(exports));
    auto schema = exports.take();
    BOOST_CHECK_EQUAL(schema->channelCount, 1);
    BOOST_CHECK_EQUAL(schema->maxSegmentDuration, 0);
    BOOST_CHECK_EQUAL(schema->alternatives, 3);
}

BOOST_AUTO_TEST_CASE(test_KeyExports_RefusesAMissingSampleRate) {
    auto exports = read(writeKey("missing-rate", R"("channelCount": 1)"));
    BOOST_REQUIRE(!exports);
    BOOST_CHECK(exports.error().code() == srt::Error::InvalidFormat);
    BOOST_CHECK(exports.error().message().find("sampleRate") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(test_KeyExports_RefusesAnUnknownKey) {
    auto exports = read(writeKey("unknown-key", R"("sampleRate": 22050, "vocabulary": 24)"));
    BOOST_REQUIRE(!exports);
    BOOST_CHECK(exports.error().code() == srt::Error::InvalidFormat);
}

BOOST_AUTO_TEST_CASE(test_KeyExports_RefusesNoAlternatives) {
    auto exports = read(writeKey("no-alternatives", R"("sampleRate": 22050, "alternatives": 0)"));
    BOOST_REQUIRE(!exports);
    BOOST_CHECK(exports.error().code() == srt::Error::InvalidFormat);
}

// The payloads carry the contract identity, and a result starts without a key so that a provider
// that assigns nothing reports no key rather than an arbitrary one.
BOOST_AUTO_TEST_CASE(test_KeyPayloads_CarryTheContract) {
    BOOST_CHECK_EQUAL(KeyApi::Contract.interfaceId(), "org.openvpi.otter.inference.Key");
    BOOST_CHECK_EQUAL(KeyApi::Contract.level(), 1);

    KeyApi::StartInput input;
    BOOST_CHECK_EQUAL(input.contract().interfaceId(), KeyApi::Contract.interfaceId());

    KeyApi::Result result;
    BOOST_CHECK_EQUAL(result.contract().interfaceId(), KeyApi::Contract.interfaceId());
    BOOST_CHECK(result.key.tonic.empty());
    BOOST_CHECK_EQUAL(result.key.confidence, 0);
    BOOST_CHECK(result.alternatives.empty());
}

BOOST_AUTO_TEST_CASE(test_KeyPayloads_SpellTheMode) {
    BOOST_CHECK_EQUAL(std::string(KeyApi::toString(KeyApi::Mode::Major)), "major");
    BOOST_CHECK_EQUAL(std::string(KeyApi::toString(KeyApi::Mode::Minor)), "minor");
}

BOOST_AUTO_TEST_SUITE_END()
