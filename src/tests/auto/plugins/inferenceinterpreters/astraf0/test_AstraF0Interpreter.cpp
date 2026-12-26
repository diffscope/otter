// The astraf0 provider against a real ONNX graph with fixture arithmetic.
//
// The fixture verifies tensor names, the boolean voiced polarity, the threshold and interpolation
// knobs, frame count and start-time anchoring. The trained-model case checks the exported weights
// against a deterministic harmonic signal.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include <stdcorelib/plugin/plugin.h>

#include <synthrt/SVS/InferenceContrib.h>
#include <synthrt/SVS/InferenceInterpreterPlugin.h>

#include <otter/Analysis/AnalysisError.h>
#include <otter/Api/F0/1/F0ApiL1.h>

#include <astraf0/AstraF0Interpreter.h>
#include <onnxutil/OnnxSupport.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

#include "TestSupport.h"

namespace F0Api = otter::Api::F0::L1;
namespace CommonApi = otter::Api::Common::L1;

namespace {

    class AstraF0Plugin : public srt::InferenceInterpreterPlugin {
    public:
        srt::Expected<std::unique_ptr<srt::ContribInterpreter>>
            create(const srt::ContribContractTriplet &triplet) override {
            if (auto served = otter::onnx::checkServed(
                    triplet, srt::ContribContractTriplet(F0Api::Contract.interfaceId(),
                                                         F0Api::Contract.level(),
                                                         otter::astraf0::Triplet.variant()));
                !served) {
                return served.takeError();
            }
            return std::unique_ptr<srt::ContribInterpreter>(
                new otter::astraf0::AstraF0Interpreter());
        }
    };

}

STDC_EXPORT_STATIC_PLUGIN(AstraF0Plugin, srt::InferenceInterpreterPlugin::IID,
                          otter::test::pluginManifest())

namespace {

    constexpr int RATE = 16000;
    constexpr double PI = 3.14159265358979323846;

    using FixturesOrSkip = otter::test::FixturesOrSkip;

    struct Host : otter::test::ModelHost {
        std::unique_ptr<F0Api::Executive> open() {
            auto spec = load("fixture-astraf0", "f0");
            auto made = F0Api::Executive::create(*spec->as<srt::InferenceSpec>());
            BOOST_REQUIRE_MESSAGE(static_cast<bool>(made), otter::test::why(made));
            return made.take();
        }
    };

    CommonApi::AudioSegment tone(double seconds, double startTime = 0, int channels = 1) {
        CommonApi::AudioSegment audio;
        audio.sampleRate = RATE;
        audio.channelCount = channels;
        audio.samples.assign(static_cast<std::size_t>(seconds * RATE) * channels, 0.5f);
        audio.startTime = startTime;
        return audio;
    }

    // A low harmonic tone at A3 exercises the trained network away from silence.
    CommonApi::AudioSegment harmonicTone(double seconds, double startTime = 0) {
        CommonApi::AudioSegment audio;
        audio.sampleRate = RATE;
        audio.channelCount = 1;
        const auto count = static_cast<std::size_t>(seconds * RATE);
        audio.samples.resize(count);
        for (std::size_t i = 0; i < count; ++i) {
            const double phase = 2.0 * PI * 220.0 * static_cast<double>(i) / RATE;
            double value = 0.0;
            for (int harmonic = 1; harmonic <= 5; ++harmonic) {
                value += std::sin(static_cast<double>(harmonic) * phase) / (1.5 * harmonic);
            }
            audio.samples[i] = static_cast<float>(0.4 * value);
        }
        audio.startTime = startTime;
        return audio;
    }

}

BOOST_TEST_GLOBAL_FIXTURE(FixturesOrSkip);

BOOST_AUTO_TEST_SUITE(test_AstraF0Interpreter)

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_RunsTheModelAndAnchorsTheCurve) {
    Host host;
    auto analyzer = host.open();

    F0Api::StartInput input;
    input.audio = tone(1.0, 12.25);
    input.interpolateUnvoiced = false;

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    // A one-second span is 100 hops. The upstream boundary frame at t = 1.0 s is outside the
    // half-open span and is removed by the provider.
    BOOST_REQUIRE_EQUAL(result->f0.size(), 100u);
    BOOST_REQUIRE_EQUAL(result->voiced.size(), result->f0.size());
    BOOST_CHECK_CLOSE(result->startTime, 12.25, 1e-9);
    BOOST_CHECK_CLOSE(result->interval, 0.01, 1e-9);

    // The fixture ramps from 100 Hz. Its confidence for phase p is (p + 0.5) / 100, so with the
    // declared 0.06 threshold phases 0 through 5 are unvoiced and phase 6 is the first voiced one.
    BOOST_CHECK_EQUAL(result->f0[0], 0.0f);
    BOOST_CHECK_EQUAL(static_cast<int>(result->voiced[0]), 0);
    BOOST_CHECK_EQUAL(static_cast<int>(result->voiced[5]), 0);
    BOOST_CHECK_EQUAL(static_cast<int>(result->voiced[6]), 1);
    BOOST_CHECK_EQUAL(result->f0[6], 106.0f);
    BOOST_CHECK_EQUAL(static_cast<int>(result->voiced[99]), 1);
    BOOST_CHECK_EQUAL(result->f0[99], 199.0f);
    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Succeeded);
}

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_EstimatesWithTheTrainedModel) {
    const auto root = otter::test::realModelsRoot();
    const auto directory = root / "otter-astraf0";
    if (!std::filesystem::is_directory(directory)) {
        std::cerr << "SKIP: no otter-astraf0 package under " << root.string() << "\n";
        std::exit(OTTER_TEST_SKIP_EXIT_CODE);
    }

    Host host;
    auto spec = host.loadDirectory(directory, "f0");
    auto made = F0Api::Executive::create(*spec->as<srt::InferenceSpec>());
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(made), otter::test::why(made));
    auto analyzer = made.take();

    F0Api::StartInput input;
    input.audio = harmonicTone(1.0, 2.0);
    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    BOOST_REQUIRE_EQUAL(result->f0.size(), 100u);
    BOOST_REQUIRE_EQUAL(result->voiced.size(), result->f0.size());
    BOOST_CHECK_CLOSE(result->startTime, 2.0, 1e-9);
    BOOST_CHECK_CLOSE(result->interval, 0.01, 1e-9);
    std::size_t voiced = 0;
    std::vector<float> interior;
    for (std::size_t i = 0; i < result->f0.size(); ++i) {
        voiced += result->voiced[i] ? 1 : 0;
        if (result->voiced[i]) {
            BOOST_CHECK_GT(result->f0[i], 0.0f);
        } else {
            BOOST_CHECK_EQUAL(result->f0[i], 0.0f);
        }
        if (i >= 10 && i <= 90) {
            interior.push_back(result->f0[i]);
        }
    }
    BOOST_CHECK_GE(voiced, 90u);
    std::sort(interior.begin(), interior.end());
    const float median = interior[interior.size() / 2];
    BOOST_CHECK_SMALL(median - 220.0f, 3.0f);
    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Succeeded);

    // The upstream front end zero-pads spans shorter than 513 samples before the STFT. The
    // provider pads before the graph and exposes only the logical frames of the host span.
    F0Api::StartInput shortInput;
    shortInput.audio = harmonicTone(1.0);
    shortInput.audio.samples.resize(160);
    auto shortResult = analyzer->start(shortInput);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(shortResult), otter::test::why(shortResult));
    BOOST_CHECK_EQUAL(shortResult.take()->f0.size(), 1u);
}

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_SendsTheThresholdToTheModel) {
    Host host;
    auto analyzer = host.open();

    const auto voicedCount = [&analyzer](double threshold) {
        F0Api::StartInput input;
        input.audio = tone(1.0);
        input.voicingThreshold = threshold;
        auto produced = analyzer->start(input);
        BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
        auto result = produced.take();
        return static_cast<int>(
            std::count(result->voiced.begin(), result->voiced.end(), std::uint8_t{1}));
    };

    // Higher thresholds accept fewer frames. The fixture makes the counts exact.
    BOOST_CHECK_EQUAL(voicedCount(0.1), 90);
    BOOST_CHECK_EQUAL(voicedCount(0.5), 50);
}

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_InterpolationFillsWhatTheFlagLeavesOut) {
    Host host;
    auto analyzer = host.open();

    F0Api::StartInput raw;
    raw.audio = tone(1.0);
    raw.voicingThreshold = 0.5;
    raw.interpolateUnvoiced = false;
    auto without = analyzer->start(raw);
    BOOST_REQUIRE(without);
    auto bare = without.take();

    F0Api::StartInput filled;
    filled.audio = tone(1.0);
    filled.voicingThreshold = 0.5;
    filled.interpolateUnvoiced = true;
    auto with = analyzer->start(filled);
    BOOST_REQUIRE(with);
    auto interpolated = with.take();

    BOOST_REQUIRE_EQUAL(bare->voiced.size(), interpolated->voiced.size());
    bool sawFilled = false;
    for (std::size_t i = 0; i < bare->voiced.size(); ++i) {
        BOOST_REQUIRE_EQUAL(bare->voiced[i], interpolated->voiced[i]);
        if (!bare->voiced[i]) {
            BOOST_CHECK_EQUAL(bare->f0[i], 0.0f);
            BOOST_CHECK_GT(interpolated->f0[i], 0.0f);
            sawFilled = true;
        }
    }
    BOOST_CHECK(sawFilled);
}

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_RetainsTheHalfOpenHostGrid) {
    Host host;
    auto analyzer = host.open();

    F0Api::StartInput exact;
    exact.audio = tone(0.0);
    exact.audio.samples.assign(160, 0.5f);
    exact.interpolateUnvoiced = false;
    auto exactResult = analyzer->start(exact);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(exactResult), otter::test::why(exactResult));
    // graph frames 0..3 from the 513-sample padded input, retained frame 0 only.
    BOOST_CHECK_EQUAL(exactResult.take()->f0.size(), 1u);

    F0Api::StartInput partial;
    partial.audio = tone(0.0);
    partial.audio.samples.assign(200, 0.5f);
    partial.interpolateUnvoiced = false;
    auto partialResult = analyzer->start(partial);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(partialResult), otter::test::why(partialResult));
    // 200 samples are not a whole number of hops, so frames 0 and 1 both cover the span.
    BOOST_CHECK_EQUAL(partialResult.take()->f0.size(), 2u);
}

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_DownmixesButRefusesToResample) {
    Host host;
    auto analyzer = host.open();

    F0Api::StartInput stereo;
    stereo.audio = tone(1.0, 0, 2);
    auto mixed = analyzer->start(stereo);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(mixed), otter::test::why(mixed));
    BOOST_CHECK_EQUAL(mixed.take()->f0.size(), 100u);

    F0Api::StartInput wrongRate;
    wrongRate.audio = tone(1.0);
    wrongRate.audio.sampleRate = 44100;
    auto refused = analyzer->start(wrongRate);
    BOOST_REQUIRE(!refused);
    BOOST_CHECK(refused.error().message().find("16000") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_RefusesADeclarationTheModelCannotHonor) {
    Host host;
    BOOST_CHECK(host.refusal("fixture-astraf0-wrong-rate").find("16000") != std::string::npos);
    BOOST_CHECK(host.refusal("fixture-astraf0-too-long").find("15") != std::string::npos);
    BOOST_CHECK(host.refusal("fixture-astraf0-no-max-duration").find("15") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_RefusesADeclarationOfTwoChannels) {
    Host host;
    const auto refusal = host.refusalError("fixture-astraf0-two-channels");
    BOOST_CHECK(refusal.code() == srt::Error::InvalidFormat);
    BOOST_CHECK(refusal.message().find("the astraf0 variant feeds its model one channel") !=
                std::string::npos);
    BOOST_CHECK(refusal.message().find("declare 2") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(test_AstraF0Interpreter_ReportsACancellation) {
    Host host;
    auto analyzer = host.open();

    F0Api::StartInput input;
    input.audio = tone(1.0);
    input.progress = [&analyzer](double value) {
        if (value == 0) {
            (void) analyzer->stop();
        }
        return true;
    };
    auto stopped = analyzer->start(input);
    BOOST_REQUIRE(!stopped);
    BOOST_CHECK(stopped.error().code() == otter::AnalysisError::Cancelled);
    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Canceled);

    F0Api::StartInput again;
    again.audio = tone(1.0);
    auto produced = analyzer->start(again);
    BOOST_CHECK_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Succeeded);
}

BOOST_AUTO_TEST_SUITE_END()
