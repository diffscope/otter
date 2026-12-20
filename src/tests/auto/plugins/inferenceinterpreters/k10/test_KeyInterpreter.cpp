// The k10 provider against a real ONNX graph.
//
// The graph is a fixture with the real signature and arithmetic in place of trained weights: it
// reports one logit per key class whose order is fixed, so the tests verify the provider's side of
// the contract. The class order reaches the result through the labels of the declaration, the
// confidences are the soft maximum of the logits, the alternates are the remaining classes in
// descending order, and a span too short to carry a key is refused. The case against the release
// package runs the trained weights when the host names their directory, and reports a skip when it
// does not. The accuracy of the trained weights is not tested here.

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <stdcorelib/plugin/plugin.h>

#include <synthrt/SVS/InferenceContrib.h>
#include <synthrt/SVS/InferenceInterpreterPlugin.h>

#include <otter/Analysis/AnalysisError.h>
#include <otter/Api/Key/1/KeyApiL1.h>

#include <onnxutil/OnnxSupport.h>
#include <k10/KeyInterpreter.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

#include "TestSupport.h"

namespace KeyApi = otter::Api::Key::L1;
namespace CommonApi = otter::Api::Common::L1;

namespace {

    // The plugin that main.cpp of k10 declares, around the interpreter that this test links. The
    // test registers it as a static plugin with the plugin.json of k10, so that discovery selects
    // this class rather than the library in the plugin tree.
    class K10Plugin : public srt::InferenceInterpreterPlugin {
    public:
        srt::Expected<std::unique_ptr<srt::ContribInterpreter>>
            create(const srt::ContribContractTriplet &triplet) override {
            if (auto served = otter::onnx::checkServed(triplet, otter::k10::Triplet); !served) {
                return served.takeError();
            }
            return std::unique_ptr<srt::ContribInterpreter>(new otter::k10::KeyInterpreter());
        }
    };

    constexpr int RATE = 22050;

    constexpr double PI = 3.14159265358979323846;

    using FixturesOrSkip = otter::test::FixturesOrSkip;

    struct Host : otter::test::ModelHost {
        std::unique_ptr<KeyApi::Executive> open() {
            auto spec = load("fixture-key", "key");
            auto made = KeyApi::Executive::create(*spec->as<srt::InferenceSpec>());
            BOOST_REQUIRE_MESSAGE(static_cast<bool>(made), otter::test::why(made));
            return made.take();
        }
    };

    CommonApi::AudioSegment tone(double seconds, float amplitude = 0.5f) {
        CommonApi::AudioSegment audio;
        audio.sampleRate = RATE;
        audio.channelCount = 1;
        audio.samples.assign(static_cast<std::size_t>(seconds * RATE), amplitude);
        return audio;
    }

    // A sustained C major triad -- C4, E4 and G4 -- as one sine per note, each at amplitude 0.3.
    // The real model case reads a key from this span, and the reference confidence recorded there
    // was computed by the python reference from the same samples.
    CommonApi::AudioSegment chord(double seconds) {
        CommonApi::AudioSegment audio;
        audio.sampleRate = RATE;
        audio.channelCount = 1;
        const auto count = static_cast<std::size_t>(seconds * RATE);
        audio.samples.resize(count);
        constexpr double FREQUENCIES[] = {261.63, 329.63, 392.00};
        constexpr double AMPLITUDE = 0.3;
        for (std::size_t i = 0; i < count; ++i) {
            const auto at = static_cast<double>(i) / RATE;
            double value = 0;
            for (const auto frequency : FREQUENCIES) {
                value += AMPLITUDE * std::sin(2.0 * PI * frequency * at);
            }
            audio.samples[i] = static_cast<float>(value);
        }
        return audio;
    }

}

STDC_EXPORT_STATIC_PLUGIN(K10Plugin, srt::InferenceInterpreterPlugin::IID,
                          otter::test::pluginManifest())

BOOST_TEST_GLOBAL_FIXTURE(FixturesOrSkip);

BOOST_AUTO_TEST_SUITE(test_KeyInterpreter)

// The fixture reports its first class highest, and the declaration labels that class C major, so
// the test observes the mapping from the class index to the key rather than the index alone.
BOOST_AUTO_TEST_CASE(test_KeyInterpreter_ReportsTheStrongestClassAsTheKey) {
    Host host;
    auto analyzer = host.open();

    KeyApi::StartInput input;
    input.audio = tone(10.0);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    BOOST_CHECK_EQUAL(result->key.tonic, "C");
    BOOST_CHECK(result->key.mode == KeyApi::Mode::Major);
    BOOST_CHECK_GT(result->key.confidence, 0.0);
    BOOST_CHECK_LT(result->key.confidence, 1.0);
    // The fixture scales its class table by a level that weights every row of the feature matrix by
    // its position, so the confidence follows that level: a buffer laid out column first reaches
    // another level and reports another confidence, which is how a wrong layout shows up here.
    // 0.51883588941494774 is the value that the fixture's arithmetic reports for this span.
    BOOST_CHECK_SMALL(result->key.confidence - 0.51883588941494774, 1e-6);
    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Succeeded);
}

// The alternates are the remaining classes in descending order of confidence, and none of them
// repeats the key.
BOOST_AUTO_TEST_CASE(test_KeyInterpreter_OrdersTheAlternatesByConfidence) {
    Host host;
    auto analyzer = host.open();

    KeyApi::StartInput input;
    input.audio = tone(10.0);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    BOOST_REQUIRE_EQUAL(result->alternatives.size(), 3u);
    // The fixture orders its classes C, C minor, C sharp major, C sharp minor, ...
    BOOST_CHECK_EQUAL(result->alternatives[0].tonic, "C");
    BOOST_CHECK(result->alternatives[0].mode == KeyApi::Mode::Minor);
    BOOST_CHECK_EQUAL(result->alternatives[1].tonic, "C#");
    BOOST_CHECK(result->alternatives[1].mode == KeyApi::Mode::Major);
    for (std::size_t i = 0; i < result->alternatives.size(); ++i) {
        BOOST_CHECK_LE(result->alternatives[i].confidence, result->key.confidence);
        if (i > 0) {
            BOOST_CHECK_LE(result->alternatives[i].confidence,
                           result->alternatives[i - 1].confidence);
        }
        BOOST_CHECK(result->alternatives[i].tonic != result->key.tonic ||
                    result->alternatives[i].mode != result->key.mode);
    }
}

// A span of digital silence carries no key. The provider reports the empty key and no alternates
// rather than the best class of logits that have nothing to rank.
BOOST_AUTO_TEST_CASE(test_KeyInterpreter_ReportsNoKeyForSilence) {
    Host host;
    auto analyzer = host.open();

    KeyApi::StartInput input;
    input.audio = tone(10.0, 0.0f);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    BOOST_CHECK(result->key.tonic.empty());
    BOOST_CHECK(result->key.mode == KeyApi::Mode::Major);
    BOOST_CHECK_EQUAL(result->key.confidence, 0.0);
    BOOST_CHECK(result->alternatives.empty());
    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Succeeded);
}

// A span above the digital silence threshold still reports the best class of the model, even when
// its samples are far quieter than a recording. The silence test must not replace the model's
// answer for quiet audio.
BOOST_AUTO_TEST_CASE(test_KeyInterpreter_ReportsTheBestKeyForQuietAudio) {
    Host host;
    auto analyzer = host.open();

    KeyApi::StartInput input;
    input.audio = tone(10.0, 1e-4f);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    BOOST_CHECK_EQUAL(result->key.tonic, "C");
    BOOST_CHECK(result->key.mode == KeyApi::Mode::Major);
    BOOST_CHECK_GT(result->key.confidence, 0.0);
    BOOST_REQUIRE_EQUAL(result->alternatives.size(), 3u);
}

// The declaration may list each key once. A repeated label is refused where the declaration is
// read, before any audio is analyzed.
BOOST_AUTO_TEST_CASE(test_KeyInterpreter_RefusesDuplicateLabels) {
    namespace fs = std::filesystem;
    const auto root = fs::temp_directory_path() / "otter-test-k10-duplicate-labels";
    std::error_code ignored;
    fs::remove_all(root, ignored);
    fs::copy(fs::path(OTTER_TEST_FIXTURE_DIR) / "fixture-key", root, fs::copy_options::recursive);

    const auto declarationPath = root / "inferences" / "key" / "inference.json";
    std::string original;
    {
        std::ifstream declarationFile(declarationPath, std::ios::binary);
        original.assign(std::istreambuf_iterator<char>(declarationFile),
                        std::istreambuf_iterator<char>());
    }
    BOOST_REQUIRE(!original.empty());
    const std::string label = "\"C/minor\"";
    const auto at = original.find(label);
    BOOST_REQUIRE(at != std::string::npos);
    std::string duplicated = original;
    duplicated.replace(at, label.size(), "\"C/major\"");
    {
        std::ofstream output(declarationPath, std::ios::binary | std::ios::trunc);
        output << duplicated;
    }

    Host host;
    auto opened = host.unit.openPackage(root, srt::SynthUnit::Load);
    BOOST_REQUIRE(!opened);
    const auto error = opened.error().rootCause();
    BOOST_CHECK(error.code() == srt::Error::InvalidFormat);
    BOOST_CHECK(error.message().find("C/major") != std::string::npos);
    fs::remove_all(root, ignored);
}

BOOST_AUTO_TEST_CASE(test_KeyInterpreter_RefusesASpanTooShortToCarryAKey) {
    Host host;
    auto analyzer = host.open();

    KeyApi::StartInput input;
    input.audio = tone(2.0);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE(!produced);
    BOOST_CHECK(produced.error().code() == srt::Error::InvalidArgument);
}

// A span can be long enough in seconds and still too short in frames, because the frame count
// follows the hop of the declaration rather than the duration: the second fixture declares one
// frame per 16384 samples, four times the hop of the first, so the shortest span that the variant
// accepts yields six frames. Three pooling layers halve the frame axis to one element and the
// runtime clamps an axis that is already empty rather than failing, so a graph run on six frames
// reports finite logits that carry no key. The provider therefore has to refuse the span itself.
BOOST_AUTO_TEST_CASE(test_KeyInterpreter_RefusesASpanWithTooFewFrames) {
    Host host;
    auto spec = host.load("fixture-key-coarse", "key");
    auto made = KeyApi::Executive::create(*spec->as<srt::InferenceSpec>());
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(made), otter::test::why(made));
    auto analyzer = made.take();

    // Exactly the shortest span that the variant accepts, so that the refusal comes from the frame
    // count and not from the duration.
    KeyApi::StartInput input;
    input.audio = tone(4.0);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(!produced, "a span of six frames should have been refused");
    BOOST_CHECK(produced.error().code() == srt::Error::InvalidArgument);
    BOOST_CHECK(produced.error().message().find("transform frames") != std::string::npos);
}

BOOST_AUTO_TEST_CASE(test_KeyInterpreter_ReportsProgress) {
    Host host;
    auto analyzer = host.open();

    KeyApi::StartInput input;
    input.audio = tone(10.0);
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

// The release package, when the host fetched one, runs the trained weights. The fixture cases pin
// the arithmetic of the provider; this one proves that the weights load and read a key from a span
// that carries one. The weights are not part of the repository, so a run that is not told where
// they are reports that it did not run.
BOOST_AUTO_TEST_CASE(test_KeyInterpreter_ReadsTheKeyOfARealModel) {
    const auto root = otter::test::realModelsRoot();
    const auto directory = root / "otter-key";
    if (!std::filesystem::is_directory(directory)) {
        std::cerr << "SKIP: no otter-key package under " << root.string() << "\n";
        std::exit(OTTER_TEST_SKIP_EXIT_CODE);
    }

    Host host;
    auto spec = host.loadDirectory(directory, "key");
    auto made = KeyApi::Executive::create(*spec->as<srt::InferenceSpec>());
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(made), otter::test::why(made));
    auto analyzer = made.take();

    KeyApi::StartInput input;
    input.audio = chord(10.0);

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), otter::test::why(produced));
    auto result = produced.take();

    // The span carries a key, so the trained weights report one rather than the empty tonic that
    // stands for silence.
    BOOST_REQUIRE(!result->key.tonic.empty());
    BOOST_CHECK(result->key.mode == KeyApi::Mode::Major || result->key.mode == KeyApi::Mode::Minor);
    BOOST_CHECK_GT(result->key.confidence, 0.0);
    BOOST_CHECK_LE(result->key.confidence, 1.0);

    // 0.1239113062620163 is the confidence that the python reference reports for this span: it
    // computes log1p of the magnitude constant-Q transform of the same samples with librosa, keeps
    // the rows [8, 200) of the 208-bin transform and runs the same graph through onnxruntime. This
    // variant reports 0.12391095049649081 for it, 3.6e-7 below the reference, which is the
    // difference between the two transforms' filter design and frame alignment. The value is a
    // regression anchor, so the model, the transform's parameters, the slice of rows and the class
    // order of the declaration all have to stay as they are for it to hold. It belongs to C major,
    // which is the strongest class that the trained weights report for this chord.
    BOOST_CHECK_SMALL(result->key.confidence - 0.1239113062620163, 1e-5);

    // The alternates are the remaining classes of the declaration in descending order of
    // confidence, and none of them repeats the key.
    BOOST_REQUIRE_EQUAL(result->alternatives.size(), 3u);
    for (std::size_t i = 0; i < result->alternatives.size(); ++i) {
        BOOST_CHECK_LE(result->alternatives[i].confidence, result->key.confidence);
        if (i > 0) {
            BOOST_CHECK_LE(result->alternatives[i].confidence,
                           result->alternatives[i - 1].confidence);
        }
        BOOST_CHECK(result->alternatives[i].tonic != result->key.tonic ||
                    result->alternatives[i].mode != result->key.mode);
    }

    BOOST_TEST_MESSAGE("the trained model reads " << result->key.tonic << " "
                                                  << KeyApi::toString(result->key.mode) << " at "
                                                  << result->key.confidence);

    BOOST_CHECK_EQUAL(analyzer->state(), srt::ITask::Succeeded);
}

BOOST_AUTO_TEST_SUITE_END()
