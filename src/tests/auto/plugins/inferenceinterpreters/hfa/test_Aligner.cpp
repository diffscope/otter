#include <limits>
#include <string>
#include <vector>

#include <otter/Analysis/AnalysisError.h>
#include <hfa/Aligner.h>

#define BOOST_TEST_MAIN
#include <boost/test/unit_test.hpp>

using otter::hfa::Aligner;
using otter::hfa::Word;

BOOST_AUTO_TEST_CASE(silence_and_language_prefixes_preserve_word_spans) {
    std::vector<Word> words{
        {"hello", 1, 1, {{"eng/h", 1, 0.5}, {"eng/eh", 1.5, 0.5}}}
    };
    BOOST_REQUIRE(Aligner::addSilence(words, 3, "SP"));
    BOOST_REQUIRE_EQUAL(words.size(), 3u);
    BOOST_CHECK_EQUAL(words[0].text, "SP");
    BOOST_CHECK_EQUAL(words[0].duration, 1);
    BOOST_CHECK_EQUAL(words[1].start, 1);
    BOOST_CHECK_EQUAL(words[2].start, 2);
    BOOST_CHECK_EQUAL(words[2].duration, 1);
    Aligner::clearLanguagePrefix(words);
    BOOST_CHECK_EQUAL(words[1].text, "hello");
    BOOST_CHECK_EQUAL(words[1].phones[0].text, "h");
    BOOST_CHECK_EQUAL(words[1].phones[1].text, "eh");
    BOOST_CHECK_EQUAL(words[0].phones[0].text, "SP");
}

BOOST_AUTO_TEST_CASE(non_speech_is_clipped_around_existing_words) {
    std::vector<Word> words{
        {"sung", 1, 1, {{"a", 1, 1}}}
    };
    BOOST_REQUIRE(Aligner::insertNonSpeech(words, {"AP", 0, 3, {{"AP", 0, 3}}}, 0.1));
    BOOST_REQUIRE_EQUAL(words.size(), 3u);
    BOOST_CHECK_EQUAL(words[0].start, 0);
    BOOST_CHECK_EQUAL(words[0].duration, 1);
    BOOST_CHECK_EQUAL(words[1].text, "sung");
    BOOST_CHECK_EQUAL(words[2].start, 2);
    BOOST_CHECK_EQUAL(words[2].duration, 1);
    auto invalid = Aligner::insertNonSpeech(words, {"empty", 0, 1, {}}, 0.1);
    BOOST_REQUIRE(!invalid);
    BOOST_CHECK(invalid.error().code() == srt::Error::InvalidArgument);
}

BOOST_AUTO_TEST_CASE(frame_count_and_decode_validation_need_no_model) {
    Aligner aligner(
        {
            {"SP", 0},
            {"a",  1}
    },
        "SP", 160, 16000);
    BOOST_CHECK_EQUAL(aligner.frameCount(1), 100);
    BOOST_CHECK_EQUAL(aligner.frameCount(0), 0);
    auto unknown = aligner.decode({}, {}, {{"unknown"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!unknown);
    BOOST_CHECK(unknown.error().code() == srt::Error::InvalidArgument);
    auto empty = aligner.decode({}, {}, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!empty);
    BOOST_CHECK(empty.error().code() == otter::AnalysisError::ModelMismatch);

    // Audio shorter than one frame is a host input error rather than a model output error.
    const std::vector<std::vector<float>> validFrames(2, std::vector<float>(100, 0.0f));
    const std::vector<float> validEdges(100, 0.0f);
    auto shortAudio = aligner.decode(validFrames, validEdges, {{"a"}, {"word"}, {0}}, 0.0);
    BOOST_REQUIRE(!shortAudio);
    BOOST_CHECK(shortAudio.error().code() == srt::Error::InvalidArgument);

    // Edge logits shorter than the frames the audio yields are refused instead of being indexed
    // past their end by the decode.
    const std::vector<std::vector<float>> frames(2, std::vector<float>(100, 0.0f));
    const std::vector<float> shortEdges(99, 0.0f);
    auto shortEdgesResult = aligner.decode(frames, shortEdges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!shortEdgesResult);
    BOOST_CHECK(shortEdgesResult.error().code() == otter::AnalysisError::ModelMismatch);

    // A class row shorter than the frames the audio yields is refused instead of being padded
    // with -inf, whether it is empty or only a little short.
    const std::vector<float> edges(100, 0.0f);
    const std::vector<std::vector<float>> shortSecondRow{
        std::vector<float>(100, 0.0f), std::vector<float>(99, 0.0f)};
    auto shortRowResult = aligner.decode(shortSecondRow, edges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!shortRowResult);
    BOOST_CHECK(shortRowResult.error().code() == otter::AnalysisError::ModelMismatch);

    const std::vector<std::vector<float>> emptySecondRow{
        std::vector<float>(100, 0.0f), {}};
    auto emptyRowResult = aligner.decode(emptySecondRow, edges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!emptyRowResult);
    BOOST_CHECK(emptyRowResult.error().code() == otter::AnalysisError::ModelMismatch);

    // A vocabulary class without a row is refused instead of decoding from -inf logits.
    const std::vector<std::vector<float>> missingRow{std::vector<float>(100, 0.0f)};
    auto missingRowResult = aligner.decode(missingRow, edges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!missingRowResult);
    BOOST_CHECK(missingRowResult.error().code() == otter::AnalysisError::ModelMismatch);

    // Rows and edges that carry the padded frames the model produces beyond the audio are
    // accepted and trimmed to the audio's frame count.
    const std::vector<std::vector<float>> paddedFrames(2, std::vector<float>(120, 0.0f));
    const std::vector<float> paddedEdges(120, 0.0f);
    auto paddedResult = aligner.decode(paddedFrames, paddedEdges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(paddedResult);

    // Several vocabulary labels can share one class index, as the real HFA vocabulary does, so
    // the model needs only one row per class index rather than one row per label.
    Aligner sharedClass({{"SP", 0}, {"a", 1}, {"a_alt", 1}}, "SP", 160, 16000);
    const std::vector<std::vector<float>> sharedFrames(2, std::vector<float>(100, 0.0f));
    auto sharedResult = sharedClass.decode(sharedFrames, edges,
                                           {{"SP", "a", "SP"}, {"word"}, {-1, 0, -1}}, 1);
    BOOST_REQUIRE(sharedResult);

    // A model output that carries a non-finite number would reach the log-softmax and the Viterbi
    // pass, so it is refused before decoding.
    const std::vector<std::vector<float>> infiniteRow{
        std::vector<float>(100, 0.0f), std::vector<float>(100, 0.0f)};
    std::vector<std::vector<float>> nanFrames = infiniteRow;
    nanFrames[1][5] = std::numeric_limits<float>::quiet_NaN();
    auto nanFramesResult = aligner.decode(nanFrames, edges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!nanFramesResult);
    BOOST_CHECK(nanFramesResult.error().code() == otter::AnalysisError::ModelMismatch);

    std::vector<std::vector<float>> infFrames = infiniteRow;
    infFrames[0][0] = std::numeric_limits<float>::infinity();
    auto infFramesResult = aligner.decode(infFrames, edges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!infFramesResult);
    BOOST_CHECK(infFramesResult.error().code() == otter::AnalysisError::ModelMismatch);

    std::vector<float> nanEdges = edges;
    nanEdges[7] = std::numeric_limits<float>::quiet_NaN();
    auto nanEdgesResult = aligner.decode(frames, nanEdges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!nanEdgesResult);
    BOOST_CHECK(nanEdgesResult.error().code() == otter::AnalysisError::ModelMismatch);

    std::vector<float> infEdges = edges;
    infEdges[3] = std::numeric_limits<float>::infinity();
    auto infEdgesResult = aligner.decode(frames, infEdges, {{"a"}, {"word"}, {0}}, 1);
    BOOST_REQUIRE(!infEdgesResult);
    BOOST_CHECK(infEdgesResult.error().code() == otter::AnalysisError::ModelMismatch);
}
