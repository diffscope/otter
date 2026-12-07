// The magnitude constant-Q transform that a key model's front end takes, tested on signals whose
// answer is known by construction.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

#include <analysisutil/Cqt.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

namespace {

    namespace cqt = otter::cqt;

    constexpr double PI = 3.14159265358979323846;

    // The bin that holds the largest magnitude of one frame, read from the bin-major layout that
    // the graph expects.
    std::size_t peakBin(const std::vector<float> &magnitude, std::size_t frames, std::size_t frame,
                        std::size_t bins) {
        std::size_t best = 0;
        for (std::size_t bin = 1; bin < bins; ++bin) {
            if (magnitude[bin * frames + frame] > magnitude[best * frames + frame]) {
                best = bin;
            }
        }
        return best;
    }

    std::vector<float> tone(double frequency, std::size_t size, int sampleRate) {
        std::vector<float> samples(size);
        for (std::size_t i = 0; i < samples.size(); ++i) {
            samples[i] = static_cast<float>(
                0.25 * std::sin(2.0 * PI * frequency * static_cast<double>(i) / sampleRate));
        }
        return samples;
    }

}

BOOST_AUTO_TEST_SUITE(test_Cqt)

// The multirate analysis lowers the hop from octave to octave, but every octave keeps one frame
// per input hop plus the frame at the start, so the frame count is the count of the input grid.
BOOST_AUTO_TEST_CASE(test_Cqt_CountsTheMultirateFrames) {
    cqt::Layout layout;
    BOOST_CHECK_EQUAL(cqt::frameCount(441000, layout), 108);
    BOOST_CHECK_EQUAL(cqt::frameCount(441000, layout), 1 + 441000 / 4096);
    BOOST_CHECK_EQUAL(cqt::frameCount(0, layout), 0);
}

// Every bin of the transform is present for every frame, and a transform of a bounded signal is
// finite and non-negative.
BOOST_AUTO_TEST_CASE(test_Cqt_KeepsEveryBinForEveryFrame) {
    cqt::Layout layout;
    const auto samples = tone(440.0, 22050, layout.sampleRate);
    const auto produced = cqt::magnitude(samples, layout);
    const auto frames = cqt::frameCount(samples.size(), layout);
    BOOST_REQUIRE(!produced.empty());
    BOOST_CHECK_EQUAL(produced.size(), frames * static_cast<std::size_t>(layout.bins));
    for (const auto value : produced) {
        BOOST_CHECK(std::isfinite(value));
        BOOST_CHECK_GE(value, 0.0f);
    }
    BOOST_CHECK_GT(*std::max_element(produced.begin(), produced.end()), 0.0f);
}

// A tone at the centre frequency of a bin puts its energy in that bin, which shows that the
// frequency grid and the octave layout map the audio onto the expected bands.
BOOST_AUTO_TEST_CASE(test_Cqt_PutsAToneInItsBin) {
    cqt::Layout layout;
    constexpr std::size_t expected = 104;
    const double frequency =
        layout.fmin * std::pow(2.0, static_cast<double>(expected) / layout.binsPerOctave);
    const auto samples = tone(frequency, 22050, layout.sampleRate);
    const auto produced = cqt::magnitude(samples, layout);
    const auto frames = cqt::frameCount(samples.size(), layout);
    BOOST_REQUIRE_EQUAL(produced.size(), frames * static_cast<std::size_t>(layout.bins));
    BOOST_CHECK_EQUAL(peakBin(produced, frames, frames / 2, static_cast<std::size_t>(layout.bins)),
                      expected);
}

// Silence has no response in any bin.
BOOST_AUTO_TEST_CASE(test_Cqt_ReportsNothingForSilence) {
    cqt::Layout layout;
    const std::vector<float> samples(8192, 0.0f);
    const auto produced = cqt::magnitude(samples, layout);
    BOOST_REQUIRE(!produced.empty());
    for (const auto value : produced) {
        BOOST_CHECK_EQUAL(value, 0.0f);
    }
}

BOOST_AUTO_TEST_CASE(test_Cqt_ReportsNothingForEmptyInput) {
    cqt::Layout layout;
    const std::vector<float> samples;
    BOOST_CHECK_EQUAL(cqt::frameCount(samples.size(), layout), 0);
    BOOST_CHECK(cqt::magnitude(samples, layout).empty());
    BOOST_CHECK(cqt::magnitude(nullptr, 0, layout).empty());
}

// A centred frame grid emits the frame at the start even when the input is shorter than a
// transform, which is the same treatment that the spectrogram gives a short buffer.
BOOST_AUTO_TEST_CASE(test_Cqt_HandlesAnInputShorterThanATransform) {
    cqt::Layout layout;
    const std::vector<float> samples(1, 0.5f);
    const auto frames = cqt::frameCount(samples.size(), layout);
    BOOST_CHECK_EQUAL(frames, 1);
    const auto produced = cqt::magnitude(samples, layout);
    BOOST_REQUIRE_EQUAL(produced.size(), frames * static_cast<std::size_t>(layout.bins));
    for (const auto value : produced) {
        BOOST_CHECK(std::isfinite(value));
        BOOST_CHECK_GE(value, 0.0f);
    }
}

BOOST_AUTO_TEST_SUITE_END()
