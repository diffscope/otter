#ifndef OTTER_TESTS_PLUGINS_INFERENCEINTERPRETERS_TIFA_GGML_INTERPRETERTESTSUPPORT_H
#define OTTER_TESTS_PLUGINS_INFERENCEINTERPRETERS_TIFA_GGML_INTERPRETERTESTSUPPORT_H

#include <system_error>

// The tifa-ggml provider.
//
// The shape mirrors its note sibling: the plumbing is verified in every run of a build that
// compiled the plugin, against a stand-in command line tool that writes a canned TextGrid, and
// what needs the real engine runs when the environment names its CLI and model, reporting itself
// as a skip otherwise.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <stdcorelib/plugin/plugin.h>

#include <synthrt/Core/PackageHandle.h>
#include <synthrt/Core/SynthUnit.h>
#include <synthrt/SVS/InferenceContrib.h>
#include <synthrt/Support/Error.h>
#include <synthrt/SVS/InferenceInterpreterPlugin.h>

#include <otter/Analysis/AnalysisError.h>
#include <otter/Api/Align/1/AlignApiL1.h>

#include <tifa-ggml/TifaGgmlInterpreter.h>

#include <boost/test/unit_test.hpp>

#include "TestSupport.h"
#include "util/ggmlutil/GgufTestWriter.h"

namespace AlignApi = otter::Api::Align::L1;
namespace CommonApi = otter::Api::Common::L1;

namespace {

    /// The plugin that main.cpp of tifa-ggml declares, around the interpreter that this test
    /// links. The test registers it as a static plugin with the plugin.json of tifa-ggml, so that
    /// discovery selects this class rather than the library in the plugin tree.
    class TifaGgmlPlugin : public srt::InferenceInterpreterPlugin {
    public:
        srt::Expected<std::unique_ptr<srt::ContribInterpreter>>
            create(const srt::ContribContractTriplet &triplet) override {
            if (triplet != srt::ContribContractTriplet(AlignApi::Contract.interfaceId(),
                                                       AlignApi::Contract.level(),
                                                       otter::tifaGgml::Triplet.variant())) {
                return srt::Error(
                    srt::Error::FeatureNotSupported,
                    "this plugin serves the " + std::string(AlignApi::Contract.interfaceId()) +
                        " contract at level " + std::to_string(AlignApi::Contract.level()) +
                        " only, in the variant " + otter::tifaGgml::Triplet.variant());
            }
            return std::unique_ptr<srt::ContribInterpreter>(
                new otter::tifaGgml::TifaGgmlInterpreter());
        }
    };

}

STDC_EXPORT_STATIC_PLUGIN(TifaGgmlPlugin, srt::InferenceInterpreterPlugin::IID,
                          otter::test::pluginManifest())

namespace {

    constexpr int RATE = 48000;

    /// The exports of the test package: one language, whose phonemes the real-engine tests replace
    /// with the ones the loaded vocabulary spells, and a silence label the gaps take.
    constexpr char EXPORTS[] = R"({
        "sampleRate": 48000,
        "channelCount": 1,
        "maxSegmentDuration": 300,
        "languages": [
            {"language": "cmn", "scheme": "pinyin", "lyrics": "scheme",
             "phonemes": ["a", "b", "n", "i", "x", "ao"]}
        ],
        "defaultLanguage": "cmn",
        "silenceLabel": "SP"
    })";

    /// The configuration of the test package. The engine, the model and the dictionaries take the
    /// places of the placeholders, so a test that names the real engine keeps the rest.
    constexpr char CONFIGURATION[] = R"({
        "cli": "cli/tifa_ggml_cli.exe",
        "model": "models/tifa.gguf",
        "dictionaries": "models",
        "languages": {"cmn": "zh"}
    })";

    /// The vocabulary the stand-in model carries: the zh phonemes the fake CLI emits and one
    /// shared symbol. The a and b labels let the rejection cases add one missing or unknown label.
    constexpr char VOCABULARY[] =
        R"({"symbols": {"zh/a": 0, "zh/b": 1, "zh/n": 2, "zh/i": 3, "zh/x": 4, "zh/ao": 5,
                         "SP": 6}, "stop_symbols": ["SP"]})";

    template <class Expected>
    std::string why(const Expected &expected) {
        return expected ? std::string() : expected.error().toString();
    }

    void skip(const char *what) {
        std::cerr << "SKIP: " << what << "\n";
        std::exit(OTTER_TEST_SKIP_EXIT_CODE);
    }

    std::string pathFromEnv(const char *name, const char *what) {
        const char *given = std::getenv(name);
        if (given == nullptr || *given == '\0') {
            skip(what);
        }
        std::string result(given);
        std::replace(result.begin(), result.end(), '\\', '/');
        return result;
    }

    /// A host that writes one package into a scratch directory and loads it through a unit that
    /// discovers the ggml interpreters from the build's plugin tree.
    struct Host {
        srt::SynthUnit unit;
        srt::PackageHandle package;
        std::filesystem::path root;

        Host() {
            const auto suffix =
                std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + "-" +
                std::to_string(std::random_device{}());
            root = std::filesystem::temp_directory_path() / ("otter-tifa-ggml-test-" + suffix);
            std::filesystem::remove_all(root);
            std::filesystem::create_directories(root / "package" / "inferences" / "align");
        }

        ~Host() {
            package.reset();
            std::error_code ignored;
            std::filesystem::remove_all(root, ignored);
        }

        /// Writes the metadata of the stand-in model whose facts the default declaration states.
        otter::test::GgufTestFile defaultModel() const {
            otter::test::GgufTestFile model;
            model.setInt32("tifa.features.audio_sample_rate", RATE);
            model.setInt32("tifa.features.hop_size", 480);
            model.setString("tifa.vocab.json", VOCABULARY);
            return model;
        }

        /// Writes \a model as the package's model file.
        void writeModel(const otter::test::GgufTestFile &model) {
            const auto path = modelFile();
            std::filesystem::create_directories(path.parent_path());
            BOOST_REQUIRE_MESSAGE(model.write(path), "cannot write " + path.string());
        }

        /// The model file the declaration resolves to.
        std::filesystem::path modelFile() const {
            return root / "package" / "inferences" / "align" / "models" / "tifa.gguf";
        }

        /// Writes the declaration of a package whose engine, model and dictionaries live at the
        /// given paths. The stand-in model carries metadata matching the default declaration.
        void write(const std::string &cliPath = OTTER_TEST_FAKE_CLI,
                   const std::string &modelPath = "models/tifa.gguf",
                   const std::string &dictPath = "models", const std::string &exports = EXPORTS,
                   const std::string &configuration = CONFIGURATION) {
            std::string wiring = configuration;
            if (const auto at = wiring.find("cli/tifa_ggml_cli.exe"); at != std::string::npos) {
                wiring.replace(at, std::strlen("cli/tifa_ggml_cli.exe"), cliPath);
            }
            if (const auto at = wiring.find("models/tifa.gguf"); at != std::string::npos) {
                wiring.replace(at, std::strlen("models/tifa.gguf"), modelPath);
            }
            if (const auto at = wiring.find("\"models\""); at != std::string::npos) {
                wiring.replace(at, std::strlen("\"models\""), "\"" + dictPath + "\"");
            }
            writeFile(root / "package" / "desc.json", R"({
                "$version": "1.0",
                "id": "otter/test-tifa-ggml",
                "version": "1.0.0.0",
                "runtimeLevel": 1,
                "contributions": {
                    "inference": [ { "id": "align", "path": "./inferences/align/inference.json" } ]
                }
            })");
            writeFile(root / "package" / "inferences" / "align" / "inference.json",
                      "{\n"
                      "    \"interface\": \"org.openvpi.otter.inference.Align\",\n"
                      "    \"level\": 1,\n"
                      "    \"variant\": \"tifa-ggml\",\n"
                      "    \"name\": \"GGML TIFA\",\n"
                      "    \"exports\": " +
                          exports +
                          ",\n"
                          "    \"configuration\": " +
                          wiring + "\n}");
            writeModel(defaultModel());
        }

        srt::ContribSpec *load() {
            auto opened = unit.openPackage(root / "package", srt::SynthUnit::Load);
            BOOST_REQUIRE_MESSAGE(static_cast<bool>(opened), why(opened));
            package = opened.take();
            auto spec = package.contribution(srt::InferenceCategory::NAME, "align");
            BOOST_REQUIRE(spec != nullptr);
            return spec;
        }

        std::string refusal() {
            auto opened = unit.openPackage(root / "package", srt::SynthUnit::Load);
            BOOST_REQUIRE(!opened);
            return opened.error().rootCause().message();
        }

        std::unique_ptr<AlignApi::Executive> open() {
            auto spec = load();
            auto made = AlignApi::Executive::create(*spec->as<srt::InferenceSpec>());
            BOOST_REQUIRE_MESSAGE(static_cast<bool>(made), why(made));
            return made.take();
        }

    private:
        static void writeFile(const std::filesystem::path &path, const std::string &text) {
            std::filesystem::create_directories(path.parent_path());
            std::ofstream out(path, std::ios::binary);
            BOOST_REQUIRE_MESSAGE(static_cast<bool>(out), "cannot write " + path.string());
            out << text;
        }
    };

    CommonApi::AudioSegment tone(double seconds, double startTime = 0) {
        CommonApi::AudioSegment audio;
        audio.sampleRate = RATE;
        audio.channelCount = 1;
        audio.samples.assign(static_cast<std::size_t>(seconds * RATE), 0.25f);
        audio.startTime = startTime;
        return audio;
    }

}


#endif // OTTER_TESTS_PLUGINS_INFERENCEINTERPRETERS_TIFA_GGML_INTERPRETERTESTSUPPORT_H
