#include <limits>
#include <vector>

#include <otter/Analysis/AnalysisError.h>
#include <hfa/NonSpeech.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

BOOST_AUTO_TEST_CASE(class_threshold_duration_and_validation) {
    otter::hfa::NonSpeech decoder({"None", "AP"}, 160, 16000);
    decoder.setThreshold(0.5);
    decoder.setMinimumDuration(0.01);
    const std::vector<std::vector<float>> logits{std::vector<float>(20, -10),
                                                 std::vector<float>(20, 10)};
    auto spans = decoder.decode(logits, 0.2, {"AP"});
    BOOST_REQUIRE(spans);
    BOOST_REQUIRE_EQUAL(spans.value().size(), 1u);
    BOOST_CHECK_EQUAL(spans.value()[0].text, "AP");
    BOOST_CHECK_SMALL(spans.value()[0].start, 1e-9);
    BOOST_CHECK_GT(spans.value()[0].duration, 0);
    auto none = decoder.decode(logits, 0.2, {});
    BOOST_REQUIRE(none);
    BOOST_CHECK(none.value().empty());
    auto unknown = decoder.decode(logits, 0.2, {"unknown"});
    BOOST_REQUIRE(!unknown);
    BOOST_CHECK(unknown.error().code() == srt::Error::InvalidArgument);
    auto empty = decoder.decode({}, 0.2, {"AP"});
    BOOST_REQUIRE(!empty);
    BOOST_CHECK(empty.error().code() == otter::AnalysisError::ModelMismatch);
    const std::vector<std::vector<float>> shortLogits{std::vector<float>(3, -10),
                                                      std::vector<float>(3, 10)};
    auto shortFrames = decoder.decode(shortLogits, 0.2, {"AP"});
    BOOST_REQUIRE(!shortFrames);
    BOOST_CHECK(shortFrames.error().code() == otter::AnalysisError::ModelMismatch);
    std::vector<std::vector<float>> nanLogits = logits;
    nanLogits[1][4] = std::numeric_limits<float>::quiet_NaN();
    auto nan = decoder.decode(nanLogits, 0.2, {"AP"});
    BOOST_REQUIRE(!nan);
    BOOST_CHECK(nan.error().code() == otter::AnalysisError::ModelMismatch);
    std::vector<std::vector<float>> infLogits = logits;
    infLogits[0][2] = std::numeric_limits<float>::infinity();
    auto inf = decoder.decode(infLogits, 0.2, {"AP"});
    BOOST_REQUIRE(!inf);
    BOOST_CHECK(inf.error().code() == otter::AnalysisError::ModelMismatch);
    decoder.setMinimumDuration(1);
    auto filtered = decoder.decode(logits, 0.2, {"AP"});
    BOOST_REQUIRE(filtered);
    BOOST_CHECK(filtered.value().empty());
}
