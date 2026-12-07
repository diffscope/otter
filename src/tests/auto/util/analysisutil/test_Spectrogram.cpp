// The magnitude spectrogram that a key model's front end takes, tested on signals whose answer is
// known by construction.

#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include <analysisutil/Spectrogram.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

namespace {

    namespace spectrogram = otter::spectrogram;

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

}

BOOST_AUTO_TEST_SUITE(test_Spectrogram)

// A centred grid emits one frame per hop plus the frame at the start.
BOOST_AUTO_TEST_CASE(test_Spectrogram_CountsTheCentredFrames) {
    spectrogram::Layout layout;
    BOOST_CHECK_EQUAL(spectrogram::frameCount(220500, layout), 1 + 220500 / 4096);
    BOOST_CHECK_EQUAL(spectrogram::frameCount(0, layout), 0);
}

// A tone whose period divides the transform length lands in one bin, which shows that the
// transform is a correct one-sided transform of the windowed frame.
BOOST_AUTO_TEST_CASE(test_Spectrogram_PutsAToneInItsBin) {
    spectrogram::Layout layout;
    layout.fftSize = 1024;
    layout.hop = 256;
    constexpr int rate = 22050;
    constexpr double frequency = 4.0 * rate / 1024.0;

    std::vector<float> samples(8192);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        samples[i] = static_cast<float>(std::sin(2.0 * PI * frequency * i / rate));
    }
    const auto produced = spectrogram::magnitude(samples, layout);
    const auto bins = static_cast<std::size_t>(layout.fftSize / 2 + 1);
    const auto frames = spectrogram::frameCount(samples.size(), layout);
    BOOST_REQUIRE_EQUAL(produced.size(), frames * bins);

    // A frame away from the padded ends sees the whole tone.
    BOOST_CHECK_EQUAL(peakBin(produced, frames, frames / 2, bins), 4u);
}

// A constant signal puts its energy in the first bin, which is the mean of the frame.
BOOST_AUTO_TEST_CASE(test_Spectrogram_PutsAConstantInTheFirstBin) {
    spectrogram::Layout layout;
    layout.fftSize = 1024;
    layout.hop = 256;
    std::vector<float> samples(8192, 0.5f);

    const auto produced = spectrogram::magnitude(samples, layout);
    const auto bins = static_cast<std::size_t>(layout.fftSize / 2 + 1);
    const auto frames = spectrogram::frameCount(samples.size(), layout);
    BOOST_REQUIRE(!produced.empty());
    BOOST_CHECK_EQUAL(peakBin(produced, frames, frames / 2, bins), 0u);
    for (const auto value : produced) {
        BOOST_CHECK(std::isfinite(value));
        BOOST_CHECK_GE(value, 0.0f);
    }
}

BOOST_AUTO_TEST_CASE(test_Spectrogram_ReportsNothingForSilence) {
    spectrogram::Layout layout;
    layout.fftSize = 1024;
    layout.hop = 256;
    const std::vector<float> samples(8192, 0.0f);
    const auto produced = spectrogram::magnitude(samples, layout);
    for (const auto value : produced) {
        BOOST_CHECK_EQUAL(value, 0.0f);
    }
}

BOOST_AUTO_TEST_CASE(test_Spectrogram_RefusesANonPowerOfTwoLength) {
    spectrogram::Layout layout;
    layout.fftSize = 1000;
    const std::vector<float> samples(8192, 0.5f);
    BOOST_CHECK(spectrogram::magnitude(samples, layout).empty());
}

BOOST_AUTO_TEST_SUITE_END()
