#include <cstdint>
#include <limits>
#include <vector>

#include <tifa/Scoring.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(segment_capacity_handles_explicit_and_implicit_padding) {
    otter::tifa::Fragments table;
    table.capacity = {0, 2, 3};
    BOOST_CHECK(otter::tifa::segmentSlots(table) == std::vector<int64_t>({0, 2, 3, 0}));
    table.capacity = {2, 3};
    BOOST_CHECK(otter::tifa::segmentSlots(table) == std::vector<int64_t>({0, 2, 3}));
}

BOOST_AUTO_TEST_CASE(malformed_fragment_shapes_are_rejected_before_scoring) {
    otter::tifa::Fragments table;
    auto invalid = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(!invalid);
    BOOST_CHECK(invalid.error().code() == srt::Error::InvalidFormat);
    table.fragments = 2;
    table.candidates = 1;
    table.descriptors = {{{0, 0}}, {{1, 1}}};
    table.lengths = {0, 1};
    table.costs.assign(4, 0);
    table.tails.assign(4, 0);
    table.capacity = {0, 1};
    auto valid = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(valid);
    BOOST_CHECK(valid.value() == std::vector<int64_t>({1}));
    table.descriptors[1][0] = 2;
    auto outOfRange = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(!outOfRange);
    BOOST_CHECK(outOfRange.error().code() == srt::Error::InvalidFormat);
}

BOOST_AUTO_TEST_CASE(negative_and_extreme_fragment_lengths_are_rejected_before_scoring) {
    otter::tifa::Fragments table;
    table.fragments = 2;
    table.candidates = 1;
    table.descriptors = {{{0, 0}}, {{1, 1}}};
    table.lengths = {0, -1};
    table.costs.assign(4, 0);
    table.tails.assign(4, 0);
    table.capacity = {0, 1};
    auto negative = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(!negative);
    BOOST_CHECK(negative.error().code() == srt::Error::InvalidFormat);
    table.lengths[1] = std::numeric_limits<std::int64_t>::max();
    auto extreme = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(!extreme);
    BOOST_CHECK(extreme.error().code() == srt::Error::InvalidFormat);
}

BOOST_AUTO_TEST_CASE(non_finite_scores_are_rejected_before_scoring) {
    otter::tifa::Fragments table;
    table.fragments = 2;
    table.candidates = 1;
    table.descriptors = {{{0, 0}}, {{1, 1}}};
    table.lengths = {0, 1};
    table.costs.assign(4, 0);
    table.tails.assign(4, 0);
    table.capacity = {0, 1};
    // The score graph marks the slots a candidate does not fit at with -inf.
    table.costs[3] = -std::numeric_limits<float>::infinity();
    auto unreachable = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(unreachable);
    BOOST_CHECK(unreachable.value() == std::vector<int64_t>({1}));
    table.costs[2] = std::numeric_limits<float>::quiet_NaN();
    auto nanCost = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(!nanCost);
    BOOST_CHECK(nanCost.error().code() == srt::Error::InvalidFormat);
    table.costs[2] = std::numeric_limits<float>::infinity();
    auto infiniteCost = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(!infiniteCost);
    BOOST_CHECK(infiniteCost.error().code() == srt::Error::InvalidFormat);
    table.costs[2] = 0.0f;
    table.tails[0] = std::numeric_limits<float>::infinity();
    auto infiniteTail = otter::tifa::chooseCandidates(table, {{true}});
    BOOST_REQUIRE(!infiniteTail);
    BOOST_CHECK(infiniteTail.error().code() == srt::Error::InvalidFormat);
}
