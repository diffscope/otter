#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

#define BOOST_TEST_MAIN
#define BOOST_TEST_NO_MAIN
#include "InterpreterTestSupport.h"

namespace {

    std::string g_testExecutable;

    struct ScopedEnvironment {
        std::string name;
        std::optional<std::string> previous;

        ScopedEnvironment(std::string variable, const std::string &value)
            : name(std::move(variable)) {
            if (const char *old = std::getenv(name.c_str()); old != nullptr) {
                previous = old;
            }
#ifdef _WIN32
            (void) _putenv_s(name.c_str(), value.c_str());
#else
            (void) setenv(name.c_str(), value.c_str(), 1);
#endif
        }

        ~ScopedEnvironment() {
#ifdef _WIN32
            (void) _putenv_s(name.c_str(), previous ? previous->c_str() : "");
#else
            if (previous) {
                (void) setenv(name.c_str(), previous->c_str(), 1);
            } else {
                (void) unsetenv(name.c_str());
            }
#endif
        }
    };

    // The test executable itself stands in for an engine that stalls before announcing readiness,
    // under the marker variable that HangingEngine sets.
    int hangBeforeReady() {
        const char *marker = std::getenv("OTTER_FAKE_CLI_HANG");
        if (marker == nullptr || *marker == '\0') {
            return 1;
        }
        if (std::FILE *file = std::fopen(marker, "wb")) {
            std::fclose(file);
        }
        while (true) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }

    void expectAnalyzerRefused(Host &host, const std::string &message) {
        auto spec = host.load();
        auto made = NoteApi::Executive::create(*spec->as<srt::InferenceSpec>());
        BOOST_REQUIRE(!made);
        const auto error = made.error().rootCause();
        BOOST_CHECK_MESSAGE(error.code() == srt::Error::InvalidFormat, error.toString());
        BOOST_CHECK_MESSAGE(error.message().find(message) != std::string::npos, error.toString());
    }

}

int main(int argc, char **argv) {
    if (argc > 1 && std::strcmp(argv[1], "serve") == 0) {
        return hangBeforeReady();
    }
    std::error_code error;
    const auto self = std::filesystem::absolute(argv[0], error);
    g_testExecutable = (error ? std::filesystem::path(argv[0]) : self).generic_string();
    return boost::unit_test::unit_test_main(&init_unit_test, argc, argv);
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_ReportsWhatTheDeclarationExports) {
    Host host;
    host.write();
    auto spec = host.load();
    auto schema = spec->exports()->as<NoteApi::Exports>();
    BOOST_REQUIRE(schema != nullptr);

    BOOST_CHECK_EQUAL(schema->sampleRate, RATE);
    BOOST_CHECK_EQUAL(schema->channelCount, 1);
    BOOST_CHECK_CLOSE(schema->maxSegmentDuration, 30.0, 1e-9);
    BOOST_CHECK(!schema->supportsKnownNotes);
    BOOST_REQUIRE_EQUAL(schema->languages.size(), 1u);
    BOOST_CHECK_EQUAL(schema->languages.front(), "cmn");
    BOOST_CHECK_EQUAL(schema->defaultLanguage, "cmn");
    BOOST_CHECK(schema->steps.honored);
    BOOST_CHECK_EQUAL(schema->steps.defaultValue, 8);
    BOOST_CHECK_CLOSE(schema->boundaryRadius.defaultValue, 0.02, 1e-9);
    BOOST_CHECK_CLOSE(schema->notePresenceCutoff.defaultValue, 0.5, 1e-9);
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_RefusesTheDeclarationsItCannotHonor) {
    // The serve protocol runs no alignment model, so a declaration that promises the alignment
    // path is refused at load, where the host can still pick another package.
    {
        Host host;
        host.writeWiring(R"({"cli": "x", "model": "y", "languages": {"cmn": 1}})",
                         R"({
                             "sampleRate": 44100,
                             "channelCount": 1,
                             "maxSegmentDuration": 30,
                             "languages": ["cmn"],
                             "defaultLanguage": "cmn",
                             "supportsKnownNotes": true
                         })");
        BOOST_CHECK(host.refusal().find("cannot be conditioned on known notes") !=
                    std::string::npos);
    }
    // A language the exports promise but the configuration does not number would leave the
    // execution without a number to pass to the model.
    {
        Host host;
        host.writeWiring(R"({"cli": "x", "model": "y", "languages": {"yue": 1}})");
        BOOST_CHECK(host.refusal().find("no numbering") != std::string::npos);
    }
    // A number above INT_MAX cannot be narrowed to the identifier the model receives without
    // wrapping into another language's slot.
    {
        Host host;
        host.writeWiring(R"({"cli": "x", "model": "y", "languages": {"cmn": 2147483648}})");
        BOOST_CHECK(host.refusal().find("32-bit integer") != std::string::npos);
    }
    // A configuration key outside the variant's own vocabulary is a misspelling, and an accepted
    // misspelling would leave the intended value silently absent.
    {
        Host host;
        host.writeWiring(
            R"({"cli": "x", "model": "y", "languages": {"cmn": 1}, "scheduleStart": 0})");
        BOOST_CHECK(host.refusal().find("scheduleStart") != std::string::npos);
    }
    // A declaration written for another engine protocol is refused instead of being handed to the
    // engine on terms this variant does not know.
    {
        Host host;
        host.writeWiring(
            R"({"cli": "x", "model": "y", "languages": {"cmn": 4}, "protocolVersion": 2})");
        BOOST_CHECK(host.refusal().find("protocol version 1") != std::string::npos);
    }
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_AcceptsProtocolVersionOne) {
    Host host;
    host.writeWiring(
        R"({"cli": "x", "model": "y", "languages": {"cmn": 4}, "protocolVersion": 1})");
    auto spec = host.load();
    BOOST_REQUIRE(spec != nullptr);
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_AnalyzerCreationChecksTheFiles) {
    // A package whose engine is missing is one that cannot run, and the refusal names it.
    {
        Host host;
        host.write("cli/game_ggml_cli.exe");
        auto spec = host.load();
        auto made = NoteApi::Executive::create(*spec->as<srt::InferenceSpec>());
        BOOST_REQUIRE(!made);
        BOOST_CHECK(made.error().rootCause().message().find("cannot find the game CLI") !=
                    std::string::npos);
    }
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/absent.gguf");
        auto spec = host.load();
        auto made = NoteApi::Executive::create(*spec->as<srt::InferenceSpec>());
        BOOST_REQUIRE(!made);
        BOOST_CHECK(made.error().rootCause().message().find("cannot find the game model") !=
                    std::string::npos);
    }
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_RejectsModelsThatContradictTheDeclaration) {
    // A declaration whose sample rate disagrees with the model would make the engine run on the
    // wrong time base while still returning ordinary-looking notes.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/game.gguf", CONFIGURATION, R"({
            "sampleRate": 48000,
            "channelCount": 1,
            "maxSegmentDuration": 30,
            "languages": ["cmn"],
            "defaultLanguage": "cmn"
        })");
        expectAnalyzerRefused(host, "sampleRate");
    }
    // A language numbered differently from the model's language map would transcribe with another
    // language than the declaration names.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/game.gguf", R"({
            "cli": "cli/game_ggml_cli.exe",
            "model": "models/game.gguf",
            "languages": {"cmn": 1},
            "timestep": 0.01
        })");
        expectAnalyzerRefused(host, "numbers the language cmn");
    }
    // A timestep that differs from the model's frame duration would mis-scale the boundary
    // radius.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/game.gguf", R"({
            "cli": "cli/game_ggml_cli.exe",
            "model": "models/game.gguf",
            "languages": {"cmn": 4},
            "timestep": 0.02
        })");
        expectAnalyzerRefused(host, "timestep");
    }
    // A model whose metadata lacks the sample rate cannot confirm the declaration at all.
    {
        Host host;
        host.write();
        otter::test::GgufTestFile model;
        model.setInt32("game.inference.hop_size", 441);
        model.setFloat32("game.inference.timestep", 0.01f);
        model.setString("game.inference.lang_map", R"({"zh": 4})");
        host.writeModel(model);
        expectAnalyzerRefused(host, "game.inference.audio_sample_rate");
    }
    // A model whose metadata lacks the language map cannot confirm the declared numbering.
    {
        Host host;
        host.write();
        otter::test::GgufTestFile model;
        model.setInt32("game.inference.audio_sample_rate", RATE);
        model.setInt32("game.inference.hop_size", 441);
        model.setFloat32("game.inference.timestep", 0.01f);
        host.writeModel(model);
        expectAnalyzerRefused(host, "game.inference.lang_map");
    }
    // Metadata that numbers languages cannot be paired with a declaration that omits the mapping:
    // the engine would otherwise receive the neutral number zero for a numbered model.
    {
        Host host;
        host.write(OTTER_TEST_FAKE_CLI, "models/game.gguf",
                   R"({"cli": "cli/game_ggml_cli.exe", "model": "models/game.gguf",
                       "timestep": 0.01})",
                   R"({"sampleRate": 44100, "channelCount": 1, "maxSegmentDuration": 30})");
        expectAnalyzerRefused(host, "declares no language mapping");
    }
    // The config.json of the engine release is checked as well where it exists beside the engine.
    {
        Host host;
        host.write();
        host.writeEngineConfig(R"({
            "samplerate": 48000,
            "timestep": 0.01,
            "languages": {"zh": 4}
        })");
        expectAnalyzerRefused(host, "config.json");
    }
    {
        Host host;
        host.write();
        host.writeEngineConfig(R"({
            "samplerate": 44100,
            "timestep": 0.01,
            "languages": {"zh": 3}
        })");
        expectAnalyzerRefused(host, "config.json");
    }
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_TranscribesAgainstTheFakeCli) {
    Host host;
    host.write();
    auto analyzer = host.open();

    NoteApi::StartInput input;
    input.audio = tone(2.0, 7.5);
    std::vector<double> reported;
    input.progress = [&reported](double value) {
        reported.push_back(value);
        return true;
    };

    auto produced = analyzer->start(input);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(produced), why(produced));
    auto result = produced.take();

    // The fake engine answers with one voiced note of half a second and one rest. The default
    // cutoff is above the confidence of a rest, so the transcription keeps the first only.
    BOOST_REQUIRE_EQUAL(result->notes.size(), 1u);
    BOOST_CHECK_EQUAL(result->notes.front().key, 60);
    BOOST_CHECK_CLOSE(result->notes.front().start, 7.5, 1e-6);
    BOOST_CHECK_CLOSE(result->notes.front().duration, 0.5, 1e-6);
    BOOST_CHECK_CLOSE(result->notes.front().confidence, 1.0, 1e-9);

    // The engine call is monolithic, so the execution reports its progress at its start and its
    // end and nowhere between.
    BOOST_REQUIRE_GE(reported.size(), 2u);
    BOOST_CHECK_CLOSE(reported.front(), 0.0, 1e-9);
    BOOST_CHECK_CLOSE(reported.back(), 1.0, 1e-9);

    // A second execution reuses the same analyzer, whose engine process is still warm.
    NoteApi::StartInput again;
    again.audio = tone(1.0, 1.0);
    auto second = analyzer->start(again);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(second), why(second));
    BOOST_REQUIRE_EQUAL(second.take()->notes.size(), 1u);
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_RejectsMalformedEngineAnswersAndRecovers) {
    struct Case {
        const char *response;
        otter::AnalysisError code;
        const char *message;
    };
    const Case cases[] = {
        {R"({"type":"ready"})",                                                                         otter::AnalysisError::ModelFailed, "without notes"         },
        {R"({"type":"notes","notes":[{"o":0.8,"d":0.2,"p":60,"v":1},{"o":0.2,"d":0.2,"p":62,"v":1}]})",
         otter::AnalysisError::ModelMismatch,                                                                                              "out of order"          },
        {R"({"type":"notes","notes":[{"o":-0.1,"d":0.2,"p":60,"v":1}]})",
         otter::AnalysisError::ModelMismatch,                                                                                              "outside the audio span"},
        {R"({"type":"notes","notes":[{"o":0.0,"d":0.0,"p":60,"v":1}]})",
         otter::AnalysisError::ModelMismatch,                                                                                              "positive duration"     },
        {R"({"type":"notes","notes":[{"o":0.0,"d":2.0,"p":60,"v":1}]})",
         otter::AnalysisError::ModelMismatch,                                                                                              "outside the audio span"},
        {R"({"type":"notes","notes":[{"o":0.0,"d":0.6,"p":60,"v":1},{"o":0.5,"d":0.2,"p":62,"v":1}]})",
         otter::AnalysisError::ModelMismatch,                                                                                              "out of order"          },
        {R"({"type":"notes","notes":[{"o":0.0,"d":0.2,"p":128,"v":1}]})",
         otter::AnalysisError::ModelMismatch,                                                                                              "MIDI range"            },
    };
    for (const auto &entry : cases) {
        Host host;
        host.write();
        auto analyzer = host.open();
        {
            const ScopedEnvironment scripted("OTTER_FAKE_GAME_ONCE", entry.response);
            NoteApi::StartInput input;
            input.audio = tone(1.0);
            auto produced = analyzer->start(input);
            BOOST_REQUIRE_MESSAGE(!produced, entry.response << " should be refused");
            BOOST_CHECK_MESSAGE(produced.error().code() == entry.code,
                                entry.response << ": " << produced.error().toString());
            BOOST_CHECK_MESSAGE(produced.error().toString().find(entry.message) !=
                                    std::string::npos,
                                entry.response << ": " << produced.error().toString());
        }
        NoteApi::StartInput retry;
        retry.audio = tone(1.0);
        auto second = analyzer->start(retry);
        BOOST_REQUIRE_MESSAGE(static_cast<bool>(second), why(second));
        BOOST_CHECK_EQUAL(second.take()->notes.size(), 1u);
    }
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_RejectsUnrepresentableKnobValues) {
    const std::pair<const char *, const char *> cases[] = {
        {"boundaryThreshold", "boundaryThreshold"},
        {"boundaryRadius",    "boundaryRadius"   },
    };
    for (const auto &[field, message] : cases) {
        Host host;
        const std::string exports =
            R"({"sampleRate":44100,"channelCount":1,"maxSegmentDuration":30,
                "languages":["cmn"],"defaultLanguage":"cmn","knobs":{")" +
            std::string(field) + R"(":{"minimum":0.0,"maximum":1e300,"default":1e300}}})";
        host.write(OTTER_TEST_FAKE_CLI, "models/game.gguf", CONFIGURATION, exports);
        auto analyzer = host.open();
        NoteApi::StartInput input;
        input.audio = tone(1.0);
        auto produced = analyzer->start(input);
        BOOST_REQUIRE(!produced);
        BOOST_CHECK(produced.error().code() == srt::Error::InvalidArgument);
        BOOST_CHECK(produced.error().toString().find(message) != std::string::npos);
    }
}

BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_RefusesKnownNotes) {
    Host host;
    host.write();
    auto analyzer = host.open();

    NoteApi::StartInput input;
    input.audio = tone(2.0);
    input.knownNotes = {
        {0.5, 0.5}
    };
    auto refused = analyzer->start(input);
    BOOST_REQUIRE(!refused);
    BOOST_CHECK(refused.error().rootCause().message().find(
                    "cannot be conditioned on known notes") != std::string::npos);
}

// A stop from another thread kills the engine while the execution waits for its answer, so the
// execution ends as canceled instead of waiting for an answer that never comes. The next
// execution starts an engine of its own.
BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_StopKillsAnEngineThatDoesNotAnswer) {
    Host host;
    host.write();
    auto analyzer = host.open();

    auto input = std::make_shared<NoteApi::StartInput>();
    input->audio = tone(1.0);

    std::mutex mutex;
    std::condition_variable done;
    bool finished = false;
    bool succeeded = true;
    std::error_code code;
    {
        const otter::test::HangingEngine hanging(host.root / "hanging");
        auto started = analyzer->startAsync(
            input, [&](srt::Expected<std::unique_ptr<NoteApi::Result>> result) {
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

    NoteApi::StartInput again;
    again.audio = tone(1.0);
    auto second = analyzer->start(again);
    BOOST_REQUIRE_MESSAGE(static_cast<bool>(second), why(second));
    BOOST_CHECK_EQUAL(second.take()->notes.size(), 1u);
}

// A stop that arrives while the engine is still announcing readiness ends the execution as
// canceled, not as a failed model load. The test executable answers the serve command itself:
// under the HangingEngine marker it creates the marker before writing anything, so the stop is
// issued while the provider waits for the readiness line.
BOOST_AUTO_TEST_CASE(test_GameGgmlInterpreter_StopBeforeReadyIsCancelled) {
    Host host;
    host.write(g_testExecutable);
    auto analyzer = host.open();

    auto input = std::make_shared<NoteApi::StartInput>();
    input->audio = tone(1.0);

    std::mutex mutex;
    std::condition_variable done;
    bool finished = false;
    bool succeeded = true;
    std::error_code code;
    {
        const otter::test::HangingEngine hanging(host.root / "hanging");
        auto started = analyzer->startAsync(
            input, [&](srt::Expected<std::unique_ptr<NoteApi::Result>> result) {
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
}
