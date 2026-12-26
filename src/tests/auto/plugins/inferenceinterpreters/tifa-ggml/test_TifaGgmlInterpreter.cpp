#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#define BOOST_TEST_MAIN
#define BOOST_TEST_NO_MAIN
#include "InterpreterTestSupport.h"

namespace {

    std::string g_testExecutable;

    // The test executable itself stands in for the alignment tool, writing the sibling
    // <model>.textgrid file of the package's model as the TextGrid. A test can therefore choose
    // the exact TextGrid the provider reads without touching the shared fake CLI or the GGUF
    // metadata the provider validates.
    int alignForTest(int argc, char **argv) {
        std::filesystem::path model;
        std::filesystem::path output;
        for (int i = 2; i < argc; ++i) {
            if (std::strcmp(argv[i], "-m") == 0 && i + 1 < argc) {
                model = argv[++i];
            } else if (std::strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
                output = argv[++i];
            }
        }
        if (model.empty() || output.empty()) {
            return 2;
        }
        std::filesystem::path gridPath = model;
        gridPath += ".textgrid";
        std::ifstream in(gridPath, std::ios::binary);
        std::ofstream out(output / "span.TextGrid", std::ios::binary);
        if (!in || !out) {
            return 1;
        }
        out << in.rdbuf();
        return out ? 0 : 1;
    }

}

int main(int argc, char **argv) {
    if (argc > 1 && std::strcmp(argv[1], "align") == 0) {
        return alignForTest(argc, argv);
    }
    std::error_code error;
    const auto self = std::filesystem::absolute(argv[0], error);
    g_testExecutable = (error ? std::filesystem::path(argv[0]) : self).generic_string();
    return boost::unit_test::unit_test_main(&init_unit_test, argc, argv);
}

namespace {

    void expectAnalyzerRefused(Host &host, const std::string &message) {
        auto spec = host.load();
        auto made = AlignApi::Executive::create(*spec->as<srt::InferenceSpec>());
        BOOST_REQUIRE(!made);
        const auto error = made.error().rootCause();
        BOOST_CHECK_MESSAGE(error.code() == srt::Error::InvalidFormat, error.toString());
        BOOST_CHECK_MESSAGE(error.message().find(message) != std::string::npos, error.toString());
    }

    std::string textGrid(const std::string &textsXmin, const std::string &textsXmax,
                         const std::string &phonesXmin, const std::string &phonesXmax) {
        std::string result = "File type = \"ooTextFile\"\n"
                             "Object class = \"TextGrid\"\n"
                             "\n"
                             "xmin = 0\n"
                             "xmax = 1\n"
                             "tiers? <exists>\n"
                             "size = 2\n"
                             "item []:\n"
                             "    item [1]:\n"
                             "        class = \"IntervalTier\"\n"
                             "        name = \"texts\"\n"
                             "        xmin = 0\n"
                             "        xmax = 1\n"
                             "        intervals: size = 1\n"
                             "        intervals [1]:\n"
                             "            xmin = ";
        result += textsXmin;
        result += "\n            xmax = ";
        result += textsXmax;
        result += "\n            text = \"ni\"\n"
                  "    item [2]:\n"
                  "        class = \"IntervalTier\"\n"
                  "        name = \"phones\"\n"
                  "        xmin = 0\n"
                  "        xmax = 1\n"
                  "        intervals: size = 1\n"
                  "        intervals [1]:\n"
                  "            xmin = ";
        result += phonesXmin;
        result += "\n            xmax = ";
        result += phonesXmax;
        result += "\n            text = \"n\"\n";
        return result;
    }

    constexpr char TEXTGRID_WITHOUT_PHONES[] = R"(File type = "ooTextFile"
Object class = "TextGrid"

xmin = 0
xmax = 1
tiers? <exists>
size = 1
item []:
    item [1]:
        class = "IntervalTier"
        name = "texts"
        xmin = 0
        xmax = 1
        intervals: size = 1
        intervals [1]:
            xmin = 0
            xmax = 1
            text = "ni"
)";

    constexpr char TEXTGRID_WITH_EMPTY_TEXTS[] = R"(File type = "ooTextFile"
Object class = "TextGrid"

xmin = 0
xmax = 1
tiers? <exists>
size = 2
item []:
    item [1]:
        class = "IntervalTier"
        name = "texts"
        xmin = 0
        xmax = 1
        intervals: size = 0
    item [2]:
        class = "IntervalTier"
        name = "phones"
        xmin = 0
        xmax = 1
        intervals: size = 1
        intervals [1]:
            xmin = 0
            xmax = 1
            text = "n"
)";

    void expectTextGridRefused(const std::string &grid, const std::string &what,
                               const std::string &message) {
        Host host;
        host.write(g_testExecutable);
        {
            auto carrier = host.modelFile();
            carrier += ".textgrid";
            std::ofstream out(carrier, std::ios::binary);
            BOOST_REQUIRE_MESSAGE(static_cast<bool>(out), "cannot write " + what);
            out << grid;
            BOOST_REQUIRE_MESSAGE(static_cast<bool>(out), "cannot write " + what);
        }
        auto analyzer = host.open();
        AlignApi::StartInput input;
        input.audio = tone(1.0);
        input.lyrics = "ni hao";
        auto produced = analyzer->start(input);
        BOOST_REQUIRE_MESSAGE(!produced, what + " should be refused");
        const auto error = produced.error();
        BOOST_CHECK_MESSAGE(error.code() == otter::AnalysisError::ModelFailed,
                            what + ": " + error.toString());
        BOOST_CHECK_MESSAGE(error.rootCause().message().find(message) != std::string::npos,
                            what + ": unexpected error " + error.toString());
    }

}

BOOST_AUTO_TEST_CASE(test_TifaGgmlInterpreter_ReportsWhatTheDeclarationExports) {
    Host host;
    host.write();
    auto spec = host.load();
    auto schema = spec->exports()->as<AlignApi::Exports>();
    BOOST_REQUIRE(schema != nullptr);

    BOOST_CHECK_EQUAL(schema->sampleRate, RATE);
    BOOST_CHECK_EQUAL(schema->channelCount, 1);
    BOOST_CHECK_CLOSE(schema->maxSegmentDuration, 300.0, 1e-9);
    BOOST_CHECK_EQUAL(schema->silenceLabel, "SP");
    BOOST_REQUIRE_EQUAL(schema->languages.size(), 1u);
    BOOST_CHECK_EQUAL(schema->languages.front().language, "cmn");
    BOOST_CHECK_EQUAL(schema->languages.front().scheme, "pinyin");
    BOOST_CHECK(schema->languages.front().lyrics == AlignApi::LyricsForm::Scheme);
    // The variant reads no knobs: the engine takes no alignment knobs the contract could carry.
    BOOST_CHECK(!schema->nonSpeechThreshold.honored);
    BOOST_CHECK(!schema->nonSpeechMinDuration.honored);
    BOOST_CHECK(!schema->gapFill.honored);
}

BOOST_AUTO_TEST_CASE(test_TifaGgmlInterpreter_RefusesTheDeclarationsItCannotHonor) {
    // The engine detects no non-speech sound, so promising one would make a search that found
    // nothing and a search that never ran the same answer.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/tifa.gguf", "path/to/dicts",
                   R"({
                       "sampleRate": 48000,
                       "channelCount": 1,
                       "maxSegmentDuration": 300,
                       "languages": [
                           {"language": "cmn", "scheme": "pinyin", "lyrics": "scheme",
                            "phonemes": ["a", "b"]}
                       ],
                       "defaultLanguage": "cmn",
                       "silenceLabel": "SP",
                       "nonSpeechPhonemes": ["AP"],
                       "defaultNonSpeechPhonemes": ["AP"]
                   })",
                   R"({"cli": "x", "model": "y", "languages": {"cmn": "zh"}})");
        BOOST_CHECK(host.refusal().find("detects no non-speech sound") != std::string::npos);
    }
    // A language the exports list without an engine code leaves the G2P without a language.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/tifa.gguf", "path/to/dicts", EXPORTS,
                   R"({"cli": "x", "model": "y", "languages": {}})");
        BOOST_CHECK(host.refusal().find("no engine code") != std::string::npos);
    }
    // A declaration written for another engine protocol is refused instead of being handed to the
    // engine on terms this variant does not know.
    {
        Host host;
        host.write(
            OTTER_TEST_FAKE_CLI, "models/tifa.gguf", "models", EXPORTS,
            R"({"cli": "x", "model": "y", "languages": {"cmn": "zh"}, "protocolVersion": 2})");
        BOOST_CHECK(host.refusal().find("protocol version 1") != std::string::npos);
    }
}

BOOST_AUTO_TEST_CASE(test_TifaGgmlInterpreter_AcceptsProtocolVersionOne) {
    Host host;
    host.write(OTTER_TEST_FAKE_CLI, "models/tifa.gguf", "models", EXPORTS,
               R"({"cli": "x", "model": "y", "languages": {"cmn": "zh"}, "protocolVersion": 1})");
    auto spec = host.load();
    BOOST_REQUIRE(spec != nullptr);
}

BOOST_AUTO_TEST_CASE(test_TifaGgmlInterpreter_AnalyzerCreationChecksTheFiles) {
    // A package whose engine is missing is one that cannot run, and the refusal names it.
    {
        Host host;
        host.write("cli/tifa_ggml_cli.exe");
        auto spec = host.load();
        auto made = AlignApi::Executive::create(*spec->as<srt::InferenceSpec>());
        BOOST_REQUIRE(!made);
        BOOST_CHECK(made.error().rootCause().message().find("cannot find the tifa CLI") !=
                    std::string::npos);
    }
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/absent.gguf");
        auto spec = host.load();
        auto made = AlignApi::Executive::create(*spec->as<srt::InferenceSpec>());
        BOOST_REQUIRE(!made);
        BOOST_CHECK(made.error().rootCause().message().find("cannot find the tifa model") !=
                    std::string::npos);
    }
}

BOOST_AUTO_TEST_CASE(test_TifaGgmlInterpreter_RejectsModelsThatContradictTheDeclaration) {
    // A declaration whose sample rate disagrees with the model would make the engine align the
    // wrong time base while still returning ordinary-looking boundaries.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/tifa.gguf", "models", R"({
            "sampleRate": 44100,
            "channelCount": 1,
            "maxSegmentDuration": 300,
            "languages": [
                {"language": "cmn", "scheme": "pinyin", "lyrics": "scheme",
                 "phonemes": ["a", "b"]}
            ],
            "defaultLanguage": "cmn",
            "silenceLabel": "SP"
        })");
        expectAnalyzerRefused(host, "sampleRate");
    }
    // A phoneme the model vocabulary does not carry would make the alignment score a padding
    // token rather than the phoneme the declaration promised.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/tifa.gguf", "models", R"({
            "sampleRate": 48000,
            "channelCount": 1,
            "maxSegmentDuration": 300,
            "languages": [
                {"language": "cmn", "scheme": "pinyin", "lyrics": "scheme",
                 "phonemes": ["a", "b", "c"]}
            ],
            "defaultLanguage": "cmn",
            "silenceLabel": "SP"
        })");
        expectAnalyzerRefused(host, "phonemes listed");
    }
    // A declaration that leaves out a phoneme the model can emit is refused as well.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/tifa.gguf", "models", R"({
            "sampleRate": 48000,
            "channelCount": 1,
            "maxSegmentDuration": 300,
            "languages": [
                {"language": "cmn", "scheme": "pinyin", "lyrics": "scheme",
                 "phonemes": ["a"]}
            ],
            "defaultLanguage": "cmn",
            "silenceLabel": "SP"
        })");
        expectAnalyzerRefused(host, "phonemes listed");
    }
    // A language code the model vocabulary does not prefix any symbol with cannot be aligned.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/tifa.gguf", "models", EXPORTS,
                   R"({"cli": "cli/tifa_ggml_cli.exe", "model": "models/tifa.gguf",
                       "dictionaries": "models", "languages": {"cmn": "yue"}})");
        expectAnalyzerRefused(host, "knows no phoneme");
    }
    // A model whose metadata lacks the sample rate cannot confirm the declaration at all.
    {
        Host host;
        host.write();
        otter::test::GgufTestFile model;
        model.setInt32("tifa.features.hop_size", 480);
        model.setString("tifa.vocab.json", VOCABULARY);
        host.writeModel(model);
        expectAnalyzerRefused(host, "tifa.features.audio_sample_rate");
    }
    // A model whose metadata lacks the vocabulary cannot confirm the declared phonemes.
    {
        Host host;
        host.write();
        otter::test::GgufTestFile model;
        model.setInt32("tifa.features.audio_sample_rate", RATE);
        model.setInt32("tifa.features.hop_size", 480);
        host.writeModel(model);
        expectAnalyzerRefused(host, "tifa.vocab.json");
    }
    // Symbol numbers are part of the model metadata. Text, negative numbers and fractions do not
    // describe token indices and are refused before an alignment can trust the vocabulary.
    const char *badVocabulary[] = {
        R"({"symbols":{"zh/a":"bad","zh/b":1,"SP":2}})",
        R"({"symbols":{"zh/a":-1,"zh/b":1,"SP":2}})",
        R"({"symbols":{"zh/a":0.5,"zh/b":1,"SP":2}})",
    };
    for (const auto *vocabulary : badVocabulary) {
        Host host;
        host.write();
        auto model = host.defaultModel();
        model.setString("tifa.vocab.json", vocabulary);
        host.writeModel(model);
        expectAnalyzerRefused(host, "non-negative integer");
    }
}

BOOST_AUTO_TEST_CASE(test_TifaGgmlInterpreter_AlignsAgainstTheFakeCli) {
    Host host;
    host.write();
    auto analyzer = host.open();

    // The fake tool aligns a leading gap and two words over one second: ni from 0.2 to 0.6 and
    // hao from 0.6 to 1, each with two phones. Against a one-second span the leading gap is the
    // only silence, and against a two-second span the second half is another.
    AlignApi::StartInput input;
    input.audio = tone(1.0, 3.0);
    input.lyrics = "ni hao";
    std::vector<double> reported;
    input.progress = [&reported](double value) {
        reported.push_back(value);
        return true;
    };

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), why(produced));
    auto result = produced.take();

    BOOST_CHECK_EQUAL(result->language, "cmn");
    BOOST_CHECK_EQUAL(result->scheme, "pinyin");
    BOOST_REQUIRE_EQUAL(result->words.size(), 3u);

    // The leading gap is a word of the silence label, and the words after it begin where their
    // own phones begin, not where the span does.
    BOOST_CHECK_EQUAL(result->words.front().text, "SP");
    BOOST_CHECK_CLOSE(result->words.front().start, 3.0, 1e-6);
    BOOST_CHECK_CLOSE(result->words.front().duration, 0.2, 1e-3);
    BOOST_REQUIRE_EQUAL(result->words.front().phones.size(), 1u);
    BOOST_CHECK_EQUAL(result->words[1].text, "ni");
    BOOST_CHECK_CLOSE(result->words[1].start, 3.2, 1e-3);
    BOOST_CHECK_CLOSE(result->words[1].duration, 0.4, 1e-3);
    BOOST_REQUIRE_EQUAL(result->words[1].phones.size(), 2u);
    BOOST_CHECK_EQUAL(result->words[1].phones.front().text, "n");
    BOOST_CHECK_EQUAL(result->words.back().text, "hao");
    BOOST_CHECK_CLOSE(result->words.back().start, 3.6, 1e-3);
    BOOST_REQUIRE_EQUAL(result->words.back().phones.size(), 2u);
    BOOST_CHECK_EQUAL(result->words.back().phones.front().text, "x");

    // The phones cover each word exactly, and the words cover the span.
    for (std::size_t i = 0; i < result->words.size(); ++i) {
        const auto &word = result->words[i];
        double covered = 0;
        for (const auto &phone : word.phones) {
            BOOST_CHECK_GT(phone.duration, 0.0);
            covered += phone.duration;
        }
        BOOST_CHECK_LE(std::abs(covered - word.duration), 1e-4);
        if (i != 0) {
            BOOST_CHECK_CLOSE(word.start,
                              result->words[i - 1].start + result->words[i - 1].duration, 1e-3);
        }
    }
    BOOST_CHECK_CLOSE(result->words.back().start + result->words.back().duration, 4.0, 1e-3);

    BOOST_REQUIRE_GE(reported.size(), 2u);
    BOOST_CHECK_CLOSE(reported.front(), 0.0, 1e-9);
    BOOST_CHECK_CLOSE(reported.back(), 1.0, 1e-9);

    // The stretch the decode attributed to no word becomes a word of the silence label, so the
    // result of a longer span still covers it.
    AlignApi::StartInput over;
    over.audio = tone(2.0);
    over.lyrics = "ni hao";
    auto padded = analyzer->start(over);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(padded), why(padded));
    auto paddedResult = padded.take();
    BOOST_REQUIRE_GE(paddedResult->words.size(), 4u);
    BOOST_CHECK_EQUAL(paddedResult->words.back().text, "SP");
    BOOST_CHECK_CLOSE(paddedResult->words.back().start, 1.0, 1e-3);
    BOOST_CHECK_CLOSE(paddedResult->words.back().start + paddedResult->words.back().duration, 2.0,
                      1e-3);
}

// A stop from another thread kills the tool while the execution waits for it to finish, so the
// execution ends as canceled instead of waiting for a tool that never finishes. The next
// execution runs a tool of its own.
BOOST_AUTO_TEST_CASE(test_TifaGgmlInterpreter_StopKillsAToolThatDoesNotFinish) {
    Host host;
    host.write();
    auto analyzer = host.open();

    auto input = std::make_shared<AlignApi::StartInput>();
    input->audio = tone(1.0);
    input->lyrics = "ni hao";

    std::mutex mutex;
    std::condition_variable done;
    bool finished = false;
    bool succeeded = true;
    std::error_code code;
    {
        const otter::test::HangingEngine hanging(host.root / "hanging");
        auto started = analyzer->startAsync(
            input, [&](srt::Expected<std::unique_ptr<AlignApi::Result>> result) {
                std::lock_guard guard(mutex);
                succeeded = static_cast<bool>(result);
                if (!result) {
                    code = result.error().code();
                }
                finished = true;
                done.notify_all();
            });
        BOOST_REQUIRE_MESSAGE(static_cast<bool>(started), why(started));
        BOOST_REQUIRE(hanging.waitUntilHanging(std::chrono::seconds(10)));

        BOOST_CHECK(analyzer->stop());
        std::unique_lock guard(mutex);
        BOOST_REQUIRE(done.wait_for(guard, std::chrono::seconds(10), [&] { return finished; }));
    }
    BOOST_CHECK(!succeeded);
    BOOST_CHECK(code == otter::AnalysisError::Cancelled);
    BOOST_CHECK(analyzer->waitForFinished());

    AlignApi::StartInput again;
    again.audio = tone(1.0);
    again.lyrics = "ni hao";
    auto second = analyzer->start(again);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(second), why(second));
    BOOST_CHECK_EQUAL(second.take()->words.size(), 3u);
}

BOOST_AUTO_TEST_CASE(test_TifaGgmlInterpreter_RejectsMalformedTextGrids) {
    expectTextGridRefused(textGrid("0", "1", "0", "nan"), "NaN xmax", "is malformed");
    expectTextGridRefused(textGrid("0", "1", "0", "inf"), "infinite xmax", "is malformed");
    expectTextGridRefused(textGrid("0", "1", "0", "1junk"), "trailing characters", "is malformed");
    expectTextGridRefused(textGrid("0", "1", "0", ""), "empty xmax", "is malformed");
    expectTextGridRefused(textGrid("0", "1", "-0.1", "1"), "negative xmin", "is malformed");
    expectTextGridRefused(textGrid("0", "1", "0.8", "0.2"), "reversed bounds", "is malformed");
    expectTextGridRefused(textGrid("0", "1", "0", "0"), "zero-length phone",
                          "placed no word inside the span");
    expectTextGridRefused(textGrid("0", "1", "2", "3"), "phone outside every word",
                          "placed no word inside the span");
    expectTextGridRefused(TEXTGRID_WITHOUT_PHONES, "missing phones tier",
                          "holds no phones intervals");
    expectTextGridRefused(TEXTGRID_WITH_EMPTY_TEXTS, "empty texts tier",
                          "holds no texts intervals");
    expectTextGridRefused(textGrid("0", "1", "0", "1") + "text = \"" +
                              std::string(64 * 1024 + 1, 'x') + "\"",
                          "overlong line", "is malformed");
    {
        std::string unquoted = textGrid("0", "1", "0", "1");
        const auto at = unquoted.find("text = \"ni\"");
        unquoted.replace(at, std::strlen("text = \"ni\""), "text = ni");
        expectTextGridRefused(unquoted, "unquoted text", "is malformed");
    }
    {
        std::string undeclared = textGrid("0", "1", "0", "1");
        const auto at = undeclared.find("text = \"n\"");
        undeclared.replace(at, std::strlen("text = \"n\""), "text = \"q\"");
        expectTextGridRefused(undeclared, "undeclared phone", "undeclared phoneme q");
    }
}
