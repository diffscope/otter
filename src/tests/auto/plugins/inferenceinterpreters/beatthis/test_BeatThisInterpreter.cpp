// The beatthis provider against a real ONNX graph.
//
// The fixture graph has the real signature and arithmetic in place of trained weights: it reports
// a frame that holds a sample above a threshold as a beat, and every fourth of those as a
// downbeat. The fixture cases therefore verify the provider's side of the contract: the chunk that
// reaches the model, the aggregation across chunks, the tempo the beat grid implies, the snapping
// of downbeats onto beats, and the anchoring of every time at the start time the host states. The
// case against the release package runs the trained weights when the host names their directory,
// and reports a skip when it does not.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include <stdcorelib/plugin/plugin.h>

#include <synthrt/SVS/InferenceContrib.h>
#include <synthrt/SVS/InferenceInterpreterPlugin.h>

#include <otter/Analysis/AnalysisError.h>
#include <otter/Api/Tempo/1/TempoApiL1.h>

#include <onnxutil/OnnxSupport.h>
#include <beatthis/BeatThisOutput.h>
#include <beatthis/BeatThisInterpreter.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

#include "TestSupport.h"

namespace TempoApi = otter::Api::Tempo::L1;
namespace CommonApi = otter::Api::Common::L1;

namespace {

    // The plugin that main.cpp of beatthis declares, around the interpreter that this test links.
    // The test registers it as a static plugin with the plugin.json of beatthis, so that discovery
    // selects this class rather than the library in the plugin tree.
    class BeatThisPlugin : public srt::InferenceInterpreterPlugin {
    public:
        srt::Expected<std::unique_ptr<srt::ContribInterpreter>>
            create(const srt::ContribContractTriplet &triplet) override {
            if (auto served = otter::onnx::checkServed(triplet, otter::beatthis::Triplet);
                !served) {
                return served.takeError();
            }
            return std::unique_ptr<srt::ContribInterpreter>(
                new otter::beatthis::BeatThisInterpreter());
        }
    };

    constexpr int RATE = 22050;

    using FixturesOrSkip = otter::test::FixturesOrSkip;

    struct Host : otter::test::ModelHost {
        std::unique_ptr<TempoApi::Executive> open() {
            auto spec = load("fixture-tempo", "tempo");
            auto made = TempoApi::Executive::create(*spec->as<srt::InferenceSpec>());
            BOOST_REQUIRE_MESSAGE(static_cast<bool>(made), otter::test::why(made));
            return made.take();
        }
    };

    // A click track whose clicks are \a interval seconds apart: the fixture graph reports one beat
    // per click, so the tempo the provider has to report is 60 / interval.
    CommonApi::AudioSegment clicks(double seconds, double interval, double startTime = 0) {
        CommonApi::AudioSegment audio;
        audio.sampleRate = RATE;
        audio.channelCount = 1;
        audio.startTime = startTime;
        audio.samples.assign(static_cast<std::size_t>(seconds * RATE), 0.0f);
        const auto step = static_cast<std::size_t>(interval * RATE);
        for (std::size_t at = 0; at < audio.samples.size(); at += step) {
            audio.samples[at] = 1.0f;
        }
        return audio;
    }

    // The 120 BPM reference track that the real model case reads. The recording lives beside the
    // datasets rather than in this repository, so a machine without it falls back to the
    // synthesized track below, which states the same grid.
    constexpr char REFERENCE_TRACK[] =
        "D:/python/BPM-Analyzer/datasets/bpm-reference/fixtures/click_120bpm_20s.wav";

    // Reads a 16-bit PCM WAV into a mono segment at \a rate.
    //
    // The reference track is mono at 44.1 kHz, which the model cannot consume at its rate, so the
    // channels are mixed and each \a rate period is averaged into one sample. Any other layout is
    // refused, and the caller synthesizes the track it needs.
    bool readWave(const std::filesystem::path &path, int rate, CommonApi::AudioSegment &audio) {
        std::ifstream stream(path, std::ios::binary);
        if (!stream) {
            return false;
        }
        const std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(stream)),
                                               std::istreambuf_iterator<char>());
        const auto word = [&bytes](std::size_t at) {
            return static_cast<std::uint16_t>(bytes[at] | (bytes[at + 1] << 8));
        };
        const auto dword = [&bytes](std::size_t at) {
            return static_cast<std::uint32_t>(bytes[at]) |
                   (static_cast<std::uint32_t>(bytes[at + 1]) << 8) |
                   (static_cast<std::uint32_t>(bytes[at + 2]) << 16) |
                   (static_cast<std::uint32_t>(bytes[at + 3]) << 24);
        };
        if (bytes.size() < 12 ||
            std::string(reinterpret_cast<const char *>(bytes.data()), 4) != "RIFF" ||
            std::string(reinterpret_cast<const char *>(bytes.data() + 8), 4) != "WAVE") {
            return false;
        }

        std::uint16_t format = 0;
        std::uint16_t channels = 0;
        std::uint16_t bits = 0;
        std::uint32_t sampleRate = 0;
        const unsigned char *data = nullptr;
        std::size_t dataSize = 0;
        for (std::size_t at = 12; at + 8 <= bytes.size();) {
            const auto id = std::string(reinterpret_cast<const char *>(bytes.data() + at), 4);
            const auto size = static_cast<std::size_t>(dword(at + 4));
            at += 8;
            if (at + size > bytes.size()) {
                return false;
            }
            if (id == "fmt " && size >= 16) {
                format = word(at);
                channels = word(at + 2);
                sampleRate = dword(at + 4);
                bits = word(at + 14);
            } else if (id == "data") {
                data = bytes.data() + at;
                dataSize = size;
            }
            at += size + (size & 1u);
        }
        if (format != 1 || channels < 1 || bits != 16 || data == nullptr || sampleRate == 0 ||
            sampleRate % static_cast<std::uint32_t>(rate) != 0) {
            return false;
        }

        const auto divisor = sampleRate / static_cast<std::uint32_t>(rate);
        const auto frames = dataSize / (static_cast<std::size_t>(channels) * 2);
        const auto count = frames / divisor;
        if (count == 0) {
            return false;
        }

        audio.sampleRate = rate;
        audio.channelCount = 1;
        audio.startTime = 0;
        audio.samples.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            double sum = 0;
            for (std::uint32_t k = 0; k < divisor; ++k) {
                const auto frame = i * divisor + k;
                for (std::uint16_t c = 0; c < channels; ++c) {
                    const auto offset = (frame * channels + c) * 2;
                    const auto sample =
                        static_cast<std::uint16_t>(data[offset] | (data[offset + 1] << 8));
                    sum += static_cast<std::int16_t>(sample) / 32768.0;
                }
            }
            audio.samples[i] = static_cast<float>(sum / (divisor * channels));
        }
        return true;
    }

    CommonApi::AudioSegment realClickTrack() {
        CommonApi::AudioSegment audio;
        if (readWave(REFERENCE_TRACK, RATE, audio)) {
            std::cerr << "the real model reads " << REFERENCE_TRACK << " (" << audio.samples.size()
                      << " samples at " << audio.sampleRate << " Hz)\n";
            return audio;
        }
        std::cerr
            << "the real model reads a synthesized click track; no readable 16-bit PCM WAV at "
            << REFERENCE_TRACK << "\n";
        return clicks(20.0, 0.5);
    }

    // Writes a beatthis package whose configuration object is the raw JSON text \a configuration,
    // so that a number a JSON writer would not produce can reach the reader through the parser.
    void writeBeatThisConfiguration(const std::filesystem::path &root,
                                    const std::string &configuration) {
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root / "inferences" / "tempo");
        {
            std::ofstream manifest(root / "desc.json");
            BOOST_REQUIRE_MESSAGE(manifest.is_open(),
                                  "cannot write " << (root / "desc.json").string());
            manifest << R"({"$version": "1.0", "id": "otter/test-beatthis-configuration", )"
                     << R"("version": "1.0.0.0", "compatVersion": "1.0.0.0", "runtimeLevel": 1, )"
                     << R"("contributions": {"inference": [{"id": "tempo", "path": )"
                     << R"("./inferences/tempo/inference.json"}]}})";
        }
        {
            const auto path = root / "inferences" / "tempo" / "inference.json";
            std::ofstream declaration(path);
            BOOST_REQUIRE_MESSAGE(declaration.is_open(), "cannot write " << path.string());
            declaration
                << R"({"interface": "org.openvpi.otter.inference.Tempo", "level": 1, )"
                << R"("variant": "beatthis", "name": "BeatThis", "exports": {"sampleRate": 22050, )"
                << R"("channelCount": 1}, "configuration": )" << configuration << "}";
        }
        {
            std::ofstream model(root / "inferences" / "tempo" / "tempo.onnx", std::ios::binary);
            model << '\0';
        }
    }

    // Writes a beatthis package whose configuration adds \a field with the raw JSON text \a
    // value to the model path.
    void writeBeatThis(const std::filesystem::path &root, const char *field, const char *value) {
        writeBeatThisConfiguration(root, std::string(R"({"model": "./tempo.onnx", ")") + field +
                                             R"(": )" + value + "}");
    }

}

STDC_EXPORT_STATIC_PLUGIN(BeatThisPlugin, srt::InferenceInterpreterPlugin::IID,
                          otter::test::pluginManifest())

BOOST_TEST_GLOBAL_FIXTURE(FixturesOrSkip);

BOOST_AUTO_TEST_SUITE(test_BeatThisInterpreter)

BOOST_AUTO_TEST_CASE(test_BeatThisInterpreter_ReportsTheClickRate) {
    Host host;
    auto analyzer = host.open();

    TempoApi::StartInput input;
    input.audio = clicks(10.0, 1.0, 12.25);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    // One click per second is 60 beats per minute.
    BOOST_CHECK_CLOSE(result->bpm, 60.0, 1.0);

    // Ten seconds of clicks yield ten beats, and the first one carries the start time the host
    // stated plus the offset of the frame grid.
    BOOST_REQUIRE_GE(result->beats.size(), 9u);
    BOOST_CHECK_LE(result->beats.size(), 11u);
    BOOST_CHECK_GE(result->beats.front(), 12.25);
    BOOST_CHECK_LT(result->beats.front(), 12.25 + 0.25);

    // Every interval is the one second that the grid implies.
    for (std::size_t i = 1; i < result->beats.size(); ++i) {
        BOOST_CHECK_CLOSE(result->beats[i] - result->beats[i - 1], 1.0, 2.0);
    }

    // The fixture marks every fourth beat as a downbeat, so the two downbeats of ten seconds are
    // among the beats rather than beside them.
    BOOST_REQUIRE_GE(result->downbeats.size(), 1u);
    for (const auto downbeat : result->downbeats) {
        BOOST_CHECK_GE(downbeat, 12.25);
        bool onABeat = false;
        for (const auto beat : result->beats) {
            onABeat = onABeat || std::abs(beat - downbeat) < 1e-6;
        }
        BOOST_CHECK_MESSAGE(onABeat, "a downbeat has to be one of the beats");
    }
    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Succeeded);
}

BOOST_AUTO_TEST_CASE(test_BeatThisInterpreter_ReportsTwoClicksPerSecond) {
    Host host;
    auto analyzer = host.open();

    TempoApi::StartInput input;
    input.audio = clicks(10.0, 0.5);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    BOOST_CHECK_CLOSE(result->bpm, 120.0, 1.0);
    BOOST_REQUIRE_GE(result->beats.size(), 18u);
    BOOST_CHECK_LE(result->beats.size(), 22u);
}

// A span too short for a beat grid is refused instead of being answered with a tempo that a
// handful of frames cannot support.
BOOST_AUTO_TEST_CASE(test_BeatThisInterpreter_RefusesASpanTooShortForAGRID) {
    Host host;
    auto analyzer = host.open();

    TempoApi::StartInput input;
    input.audio = clicks(2.0, 0.5);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE(!produced);
    BOOST_CHECK(produced.error().code() == srt::Error::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(test_BeatThisInterpreter_ReportsProgress) {
    Host host;
    auto analyzer = host.open();

    TempoApi::StartInput input;
    input.audio = clicks(10.0, 1.0);
    std::vector<double> reported;
    input.progress = [&reported](double value) {
        reported.push_back(value);
        return true;
    };

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    BOOST_REQUIRE(!reported.empty());
    BOOST_CHECK_CLOSE(reported.back(), 1.0, 1e-9);
}

// The configuration reader accepts minLogit as a number that may be negative and fps as a
// positive number, but neither may be an infinity. A decimal that overflows parses as one, so a
// declaration carrying it is refused at load.
BOOST_AUTO_TEST_CASE(test_BeatThisInterpreter_RefusesNonFiniteConfigurationValues) {
    struct Scratch {
        std::filesystem::path path;

        ~Scratch() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    };

    Host host;
    int index = 0;
    for (const char *field : {"fps", "minLogit"}) {
        for (const char *value : {"1e999", "-1e999"}) {
            Scratch scratch{std::filesystem::temp_directory_path() /
                            ("otter-beatthis-nonfinite-" + std::to_string(index++))};
            writeBeatThis(scratch.path, field, value);
            auto opened = host.unit.openPackage(scratch.path, srt::SynthUnit::Load);
            BOOST_REQUIRE_MESSAGE(!opened, field << " " << value << " should be refused");
            const auto refusal = opened.error().rootCause();
            BOOST_CHECK_MESSAGE(refusal.code() == srt::Error::InvalidFormat,
                                field << " " << value << ": " << refusal.message());
            BOOST_CHECK_MESSAGE(refusal.message().find(field) != std::string::npos,
                                field << " " << value << ": " << refusal.message());
            BOOST_CHECK_MESSAGE(refusal.message().find("finite") != std::string::npos,
                                field << " " << value << ": " << refusal.message());
        }
    }
}

// The chunking and post-processing parameters are checked when the declaration is read, including
// the defaults of omitted fields. A bad relation would overflow the frame arithmetic or make the
// chunk stride non-positive, so the package is refused at load.
BOOST_AUTO_TEST_CASE(test_BeatThisInterpreter_RefusesInvalidConfigurationValues) {
    struct Scratch {
        std::filesystem::path path;

        ~Scratch() {
            std::error_code ignored;
            std::filesystem::remove_all(path, ignored);
        }
    };

    struct Case {
        const char *configuration;
        const char *field;
    };
    const Case cases[] = {
        {R"({"model": "./tempo.onnx", "frames": 10, "border": 5})", "frames"      },
        {R"({"model": "./tempo.onnx", "border": 751})",             "frames"      },
        {R"({"model": "./tempo.onnx", "reflectPad": 536870912})",   "reflectPad"  },
        {R"({"model": "./tempo.onnx", "reflectPad": 2147483647})",  "reflectPad"  },
        {R"({"model": "./tempo.onnx", "frames": 0})",               "frames"      },
        {R"({"model": "./tempo.onnx", "border": 0})",               "border"      },
        {R"({"model": "./tempo.onnx", "samples": 0})",              "samples"     },
        {R"({"model": "./tempo.onnx", "hop": 0})",                  "hop"         },
        {R"({"model": "./tempo.onnx", "maxpoolWidth": 0})",         "maxpoolWidth"},
        {R"({"model": "./tempo.onnx", "maxpoolWidth": 2})",         "maxpoolWidth"},
        {R"({"model": "./tempo.onnx", "dedupWidth": 0})",           "dedupWidth"  },
        {R"({"model": "./tempo.onnx", "fps": 0})",                  "fps"         },
    };

    Host host;
    int index = 0;
    for (const auto &entry : cases) {
        Scratch scratch{std::filesystem::temp_directory_path() /
                        ("otter-beatthis-config-" + std::to_string(index++))};
        writeBeatThisConfiguration(scratch.path, entry.configuration);
        auto opened = host.unit.openPackage(scratch.path, srt::SynthUnit::Load);
        BOOST_REQUIRE_MESSAGE(!opened, entry.configuration << " should be refused");
        const auto refusal = opened.error().rootCause();
        BOOST_CHECK_MESSAGE(refusal.code() == srt::Error::InvalidFormat,
                            entry.configuration << ": " << refusal.message());
        BOOST_CHECK_MESSAGE(refusal.message().find(entry.field) != std::string::npos,
                            entry.configuration << ": " << refusal.message());
    }

    // A declaration at the accepted boundaries still loads: frames just above twice border, the
    // largest reflectPad that leaves room for its product with four, and defaults for the rest.
    const std::string accepted[] = {
        R"({"model": "./tempo.onnx", "frames": 13, "border": 6})",
        R"({"model": "./tempo.onnx", "reflectPad": 536870911})",
        R"({"model": "./tempo.onnx"})",
    };
    for (const auto &configuration : accepted) {
        Scratch scratch{std::filesystem::temp_directory_path() /
                        ("otter-beatthis-accepted-" + std::to_string(index++))};
        writeBeatThisConfiguration(scratch.path, configuration);
        auto opened = host.unit.openPackage(scratch.path, srt::SynthUnit::Load);
        BOOST_REQUIRE_MESSAGE(static_cast<bool>(opened),
                              configuration << ": " << otter::test::why(opened));
    }
}

// The model emits one float logit per frame of a chunk. A wrong type, shape or value is a model
// mismatch instead of a curve that silently leaves frames uncovered or carries NaN into the peak
// search.
BOOST_AUTO_TEST_CASE(test_BeatThisInterpreter_RejectsMalformedModelOutput) {
    constexpr int FRAMES = 4;
    const std::vector<float> values{1.0f, 2.0f, 3.0f, 4.0f};
    auto tensor = ds::Tensor::createFromView<float>(
        {1, FRAMES}, stdc::array_view<float>(values.data(), values.size()));
    BOOST_REQUIRE(tensor);
    auto kept = otter::beatthis::readChunkLogits(tensor.take(), FRAMES, "beat_logits");
    BOOST_REQUIRE(kept);
    BOOST_REQUIRE_EQUAL(kept->size(), 4u);
    BOOST_CHECK_EQUAL((*kept)[2], 3.0);

    auto missing = otter::beatthis::readChunkLogits(nullptr, FRAMES, "beat_logits");
    BOOST_REQUIRE(!missing);
    BOOST_CHECK(missing.error().code() == otter::AnalysisError::ModelFailed);

    auto wrongType = ds::Tensor::createScalar<std::int64_t>(1);
    BOOST_REQUIRE(wrongType);
    auto wrongTypeResult =
        otter::beatthis::readChunkLogits(wrongType.take(), FRAMES, "beat_logits");
    BOOST_REQUIRE(!wrongTypeResult);
    BOOST_CHECK(wrongTypeResult.error().code() == otter::AnalysisError::ModelMismatch);

    const std::vector<std::vector<std::int64_t>> wrongShapes = {
        {FRAMES},
        {1, FRAMES + 1},
        {2, FRAMES},
    };
    for (const auto &shape : wrongShapes) {
        auto wrongShape = ds::Tensor::createFilled<float>(shape, 0.0f);
        BOOST_REQUIRE(wrongShape);
        auto wrongShapeResult =
            otter::beatthis::readChunkLogits(wrongShape.take(), FRAMES, "beat_logits");
        BOOST_REQUIRE(!wrongShapeResult);
        BOOST_CHECK(wrongShapeResult.error().code() == otter::AnalysisError::ModelMismatch);
    }

    auto nanValues = values;
    nanValues[1] = std::numeric_limits<float>::quiet_NaN();
    auto nanTensor = ds::Tensor::createFromView<float>(
        {1, FRAMES}, stdc::array_view<float>(nanValues.data(), nanValues.size()));
    BOOST_REQUIRE(nanTensor);
    auto nanResult = otter::beatthis::readChunkLogits(nanTensor.take(), FRAMES, "beat_logits");
    BOOST_REQUIRE(!nanResult);
    BOOST_CHECK(nanResult.error().code() == otter::AnalysisError::ModelMismatch);
    auto infValues = values;
    infValues[3] = std::numeric_limits<float>::infinity();
    auto infTensor = ds::Tensor::createFromView<float>(
        {1, FRAMES}, stdc::array_view<float>(infValues.data(), infValues.size()));
    BOOST_REQUIRE(infTensor);
    auto infResult = otter::beatthis::readChunkLogits(infTensor.take(), FRAMES, "beat_logits");
    BOOST_REQUIRE(!infResult);
    BOOST_CHECK(infResult.error().code() == otter::AnalysisError::ModelMismatch);
}

// The release package, when the host fetched one, runs the trained weights. The fixture cases pin
// the arithmetic of the provider; this one proves that the weights load and that the tempo they
// report for a 120 BPM track is the tempo the track states. The weights are not part of the
// repository, so a run that is not told where they are reports that it did not run.
BOOST_AUTO_TEST_CASE(test_BeatThisInterpreter_DetectsTheTempoOfARealModel) {
    const auto root = otter::test::realModelsRoot();
    const auto directory = root / "otter-tempo";
    if (!std::filesystem::is_directory(directory)) {
        std::cerr << "SKIP: no otter-tempo package under " << root.string() << "\n";
        std::exit(OTTER_TEST_SKIP_EXIT_CODE);
    }

    Host host;
    auto spec = host.loadDirectory(directory, "tempo");
    auto made = TempoApi::Executive::create(*spec->as<srt::InferenceSpec>());
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(made), otter::test::why(made));
    auto analyzer = made.take();

    TempoApi::StartInput input;
    input.audio = realClickTrack();

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    // The track is 120 BPM, so a model that hears its grid reports the tempo within two beats per
    // minute.
    BOOST_CHECK_GE(result->bpm, 118.0);
    BOOST_CHECK_LE(result->bpm, 122.0);

    // The beats cover the span: the first and the last lie inside the audio the caller supplied.
    BOOST_REQUIRE(!result->beats.empty());
    const auto duration = input.audio.duration();
    BOOST_CHECK_GE(result->beats.front(), 0.0);
    BOOST_CHECK_LE(result->beats.front(), duration);
    BOOST_CHECK_GE(result->beats.back(), 0.0);
    BOOST_CHECK_LE(result->beats.back(), duration);

    BOOST_TEST_MESSAGE("the trained model reports "
                       << result->bpm << " BPM over " << result->beats.size() << " beats from "
                       << result->beats.front() << " s to " << result->beats.back() << " s, with "
                       << result->downbeats.size() << " downbeats");

    // The contract makes the downbeats a subset of the beats. A model that finds no bar line is
    // allowed to report none.
    for (const auto downbeat : result->downbeats) {
        bool onABeat = false;
        for (const auto beat : result->beats) {
            onABeat = onABeat || std::abs(beat - downbeat) < 1e-6;
        }
        BOOST_CHECK_MESSAGE(onABeat, "a downbeat has to be one of the beats");
    }
    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Succeeded);
}

BOOST_AUTO_TEST_SUITE_END()
