// The chunking and post-processing that turn beat logits into beat times, tested without a model:
// every case fixes a curve whose answer is known by construction.

#include <cmath>
#include <cstddef>
#include <vector>

#include <analysisutil/TempoPost.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

namespace {

    namespace tempo = otter::tempo;

    // A curve that is below every threshold except at the stated frames, where it is high enough
    // to be a peak.
    std::vector<double> spikes(std::size_t frames, const std::vector<int> &at,
                               double height = 2.0) {
        std::vector<double> logits(frames, -3.0);
        for (const auto index : at) {
            if (index >= 0 && static_cast<std::size_t>(index) < frames) {
                logits[static_cast<std::size_t>(index)] = height;
            }
        }
        return logits;
    }

    // A grid of peaks that every \a spacing frames, one per beat.
    std::vector<int> grid(int first, int spacing, int count) {
        std::vector<int> at;
        for (int i = 0; i < count; ++i) {
            at.push_back(first + i * spacing);
        }
        return at;
    }

}

BOOST_AUTO_TEST_SUITE(test_TempoPost)

BOOST_AUTO_TEST_CASE(test_TempoPost_SpanShorterThanOneChunkIsOneChunk) {
    const tempo::Chunking chunking;
    const auto starts = tempo::chunkStarts(20, chunking);
    BOOST_REQUIRE_EQUAL(starts.size(), 1);
    BOOST_CHECK_EQUAL(starts.front(), -chunking.border);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_LastChunkEndsInsideTheSpan) {
    const tempo::Chunking chunking;
    const auto starts = tempo::chunkStarts(3000, chunking);
    BOOST_REQUIRE_EQUAL(starts.size(), 3);
    BOOST_CHECK_EQUAL(starts[0], -6);
    BOOST_CHECK_EQUAL(starts[1], 1482);
    // The last start is moved back so that the chunk ends at the end of the span.
    BOOST_CHECK_EQUAL(starts[2], 3000 - (1500 - 6));
}

BOOST_AUTO_TEST_CASE(test_TempoPost_ChunkReflectsAtBothEnds) {
    const std::vector<float> wave{0, 1, 2, 3, 4};
    tempo::Chunking chunking;
    chunking.hop = 1;
    chunking.reflectPad = 0;
    chunking.samples = 8;
    const auto chunk = tempo::audioChunk(wave, 0, chunking);
    BOOST_REQUIRE_EQUAL(chunk.size(), 8);
    // The indices 5, 6 and 7 fold back to 3, 2 and 1: the edge sample is not repeated.
    const std::vector<float> expected{0, 1, 2, 3, 4, 3, 2, 1};
    BOOST_CHECK_EQUAL_COLLECTIONS(chunk.begin(), chunk.end(), expected.begin(), expected.end());
}

BOOST_AUTO_TEST_CASE(test_TempoPost_EarliestChunkOwnsAnOverlappedFrame) {
    // The last start is moved back, which is what makes chunks overlap.
    tempo::Chunking chunking;
    chunking.frames = 4;
    chunking.border = 1;
    const auto starts = tempo::chunkStarts(11, chunking);
    BOOST_REQUIRE_EQUAL(starts.size(), 6);

    std::vector<std::vector<double>> predictions;
    for (std::size_t k = 0; k < starts.size(); ++k) {
        predictions.push_back({static_cast<double>(k), static_cast<double>(k) + 10,
                               static_cast<double>(k) + 20, static_cast<double>(k) + 30});
    }
    const auto piece = tempo::aggregate(predictions, starts, 11, chunking);
    BOOST_REQUIRE_EQUAL(piece.size(), 11);

    // Frames 8 and 9 are covered both by the chunk that starts at 7 and by the moved-back chunk at
    // 8. The earlier chunk wins, as it does in the aggregation of the training code, so frame 9 is
    // 24 from the chunk at 7 rather than 5 from the chunk at 8.
    BOOST_CHECK_EQUAL(piece[7], 23.0);
    BOOST_CHECK_EQUAL(piece[8], 14.0);
    BOOST_CHECK_EQUAL(piece[9], 24.0);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_AdjacentPeaksMergeIntoOne) {
    const auto logits = spikes(40, {10, 11});
    const auto peaks = tempo::peakFrames(logits, tempo::Post{});
    BOOST_REQUIRE_EQUAL(peaks.size(), 1);
    BOOST_CHECK_CLOSE(peaks.front(), 10.5, 1e-9);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_ContiguousPlateauMergesAsOnePeak) {
    const std::vector<double> logits(20, 1.0);
    const auto peaks = tempo::peakFrames(logits, tempo::Post{});
    BOOST_REQUIRE_EQUAL(peaks.size(), 1);
    BOOST_CHECK_CLOSE(peaks.front(), 9.5, 1e-9);
    const auto direct = tempo::deduplicatePeaks({10.0, 11.0, 12.0}, 1);
    BOOST_REQUIRE_EQUAL(direct.size(), 1);
    BOOST_CHECK_CLOSE(direct.front(), 11.0, 1e-9);
    const auto estimate = tempo::tempoFromLogits(logits, tempo::Post{});
    BOOST_CHECK(!estimate.hasBpm);
    BOOST_REQUIRE_EQUAL(estimate.beats.size(), 1);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_InterpolationMovesThePeakTowardsTheHigherNeighbour) {
    std::vector<double> logits(9, -3.0);
    logits[2] = 1.0;
    logits[3] = 2.0;
    logits[4] = 1.5;
    const auto times = tempo::interpolatePeaks({3.0}, logits, 50.0);
    BOOST_REQUIRE_EQUAL(times.size(), 1);
    // 0.5 * (1.0 - 1.5) / (1.0 - 4.0 + 1.5) = 1/6 frames to the right.
    BOOST_CHECK_CLOSE(times.front(), (3.0 + 1.0 / 6.0) / 50.0, 1e-9);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_EdgeAndFlatPeaksKeepTheirFramePosition) {
    const auto first = tempo::interpolatePeaks({0.0}, {2.0, 1.0, 0.0}, 50.0);
    BOOST_REQUIRE_EQUAL(first.size(), 1);
    BOOST_CHECK_CLOSE(first.front(), 0.0, 1e-9);
    const auto last = tempo::interpolatePeaks({2.0}, {0.0, 1.0, 2.0}, 50.0);
    BOOST_REQUIRE_EQUAL(last.size(), 1);
    BOOST_CHECK_CLOSE(last.front(), 2.0 / 50.0, 1e-9);
    const auto flat = tempo::interpolatePeaks({1.25}, {0.0, 1.0, 2.0}, 50.0);
    BOOST_REQUIRE_EQUAL(flat.size(), 1);
    BOOST_CHECK_CLOSE(flat.front(), 1.25 / 50.0, 1e-9);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_BeatGridImpliesItsTempo) {
    // One peak every 25 frames at 50 frames per second is one beat every half second.
    const auto logits = spikes(2000, grid(10, 25, 40));
    const auto estimate = tempo::tempoFromLogits(logits, tempo::Post{});
    BOOST_REQUIRE(estimate.hasBpm);
    BOOST_CHECK_CLOSE(estimate.bpm, 120.0, 1e-6);
    BOOST_CHECK_EQUAL(estimate.beats.size(), 40);
    BOOST_CHECK(!estimate.folded);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_AlternatingStrengthsHalveTheGrid) {
    // Every other peak is much weaker, which is what the model produces when it reports both
    // beats and half beats. The strong subset implies 60 BPM, the whole grid 120.
    std::vector<double> logits(2000, -3.0);
    for (int i = 0; i < 40; ++i) {
        logits[static_cast<std::size_t>(10 + i * 25)] = (i % 2 == 0) ? 3.0 : 0.5;
    }
    const auto estimate = tempo::tempoFromLogits(logits, tempo::Post{});
    BOOST_REQUIRE(estimate.hasBpm);
    BOOST_CHECK_CLOSE(estimate.bpm, 60.0, 1e-6);
    BOOST_CHECK(estimate.folded);
    BOOST_CHECK_EQUAL(estimate.beats.size(), 20);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_TooFewBeatsReportNoTempo) {
    const auto logits = spikes(400, {10, 35, 60});
    const auto estimate = tempo::tempoFromLogits(logits, tempo::Post{});
    BOOST_CHECK(!estimate.hasBpm);
    BOOST_CHECK_EQUAL(estimate.beats.size(), 3);
}

BOOST_AUTO_TEST_CASE(test_TempoPost_DownbeatsSnapToTheClosestBeat) {
    const std::vector<double> beats{0.0, 0.5, 1.0, 1.5};
    const auto downbeats = tempo::snapToBeats({0.22, 0.51, 1.4, 1.02}, beats);
    const std::vector<double> expected{0.0, 0.5, 1.0, 1.5};
    BOOST_REQUIRE_EQUAL(downbeats.size(), expected.size());
    BOOST_CHECK_EQUAL_COLLECTIONS(downbeats.begin(), downbeats.end(), expected.begin(),
                                  expected.end());
}

BOOST_AUTO_TEST_SUITE_END()
