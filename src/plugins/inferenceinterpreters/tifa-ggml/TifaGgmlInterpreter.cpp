#include "TifaGgmlInterpreter.h"

// The forced alignment provider backed by the tifa.cpp ggml engine, driven as an external process.
//
// The ONNX variant of this contract runs five graphs and keeps the decode on the host: the
// candidate grid, the Viterbi and the reading choices are all spelled out beside the sessions.
// Here the whole pipeline lives inside the engine's command line tool, which the provider launches
// once per execution: the span and the lyrics travel as files, the tool answers with a TextGrid of
// the three tiers its dataset workflow writes, and what this variant adds on top is the contract
// side: the words of the texts tier, the phones of the phones tier, and the gaps the tool left to
// nothing, reported as words of the declaration's silence label, the same shape the ONNX variant
// reports.
//
// This port differs from the ONNX variant in the same two observable ways as its note sibling:
// the tool call is monolithic, so progress reports 0 and then 1, and a stop terminates the tool.
// And the readings of a polyphonic word are not scored against the audio: the first pronunciation
// the G2P offers is the one aligned, where the ONNX variant lets its score graph choose. A caller
// who needs another reading writes the lyrics as the scheme spelling that dictionary entry carries.

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include <stdcorelib/support/popen.h>
#include <stdcorelib/path.h>

#include <synthrt/Support/Error.h>
#include <synthrt/Support/Expected.h>
#include <synthrt/Support/Json.h>

#include <otter/Analysis/AnalysisError.h>
#include <otter/Analysis/Provider/AnalysisInput.h>
#include <otter/Analysis/Provider/AnalysisInterpreter.h>
#include <otter/Api/Align/1/AlignApiL1.h>
#include <analysisutil/ManifestValues.h>

#include <ggmlutil/EngineFiles.h>
#include <ggmlutil/GgufMetadata.h>
#include <ggmlutil/EnginePipe.h>

namespace AlignApi = otter::Api::Align::L1;

namespace otter::tifaGgml {

    namespace {

        // The name the span travels under inside the scratch directory. The tool names its outputs
        // after the audio file, so the fixed stem is what tells the provider where the TextGrid
        // lands.
        constexpr char SPAN_STEM[] = "span";

        // The version of the tifa command line protocol this variant speaks. A declaration that
        // omits the key predates it, when version 1 was the only protocol the variant knew, so its
        // absence means version 1. A declaration that names another version is refused until the
        // variant learns that protocol.
        constexpr int SUPPORTED_PROTOCOL_VERSION = 1;

        // The configuration block of this variant: the engine's command line tool, the model it
        // runs, the directory its G2P dictionaries live in, and the map from the host's language
        // identifiers to the engine's own codes. The audio format and the languages are contract
        // facts and are declared in exports.
        class TifaGgmlConfiguration : public srt::ContribConfiguration {
        public:
            TifaGgmlConfiguration() : srt::ContribConfiguration(Triplet) {
            }

            // The engine's command line tool, as shipped in its release.
            std::filesystem::path cli;

            // The GGUF model the tool runs.
            std::filesystem::path model;

            // The directory the tool resolves its G2P dictionary references against. Empty when
            // the package ships no dictionaries, in which case the tool reads them from beside the
            // model, as its own tooling does.
            std::filesystem::path dictionaries;

            // Maps the identifiers the exports list to the codes the engine speaks. A package
            // whose model carries one unprefixed vocabulary may map nothing, and the engine then
            // reads the lyrics without a language.
            std::map<std::string, std::string> languages;

            // The engine protocol version the package was written for.
            int protocolVersion = SUPPORTED_PROTOCOL_VERSION;
        };

        // One interval of one TextGrid tier, as the tool writes them: half open, in seconds.
        struct GridInterval {
            double start = 0;
            double end = 0;
            std::string text;
        };

        // The two tiers of the tool's TextGrid that the contract is built from: the semantic words
        // the caller wrote, and the phones those words were pronounced with.
        struct GridTiers {
            std::vector<GridInterval> texts;
            std::vector<GridInterval> phones;
        };

        // Reads the intervals of the texts and phones tiers of a TextGrid.
        //
        // The tool writes the long Praat text format, whose intervals are one xmin, xmax and text
        // triple after another inside the tier they belong to. The tier a triple belongs to is the
        // one whose name line came before it. A line the format does not define is
        // skipped, so a tier this variant does not read passes through.
        //
        // \return The tiers, or an \c AnalysisError::ModelFailed error if the file cannot be read,
        //         carries an over-long or malformed line, carries a malformed or non-finite
        //         interval, or lacks intervals in either tier.
        srt::Expected<GridTiers> readTextGrid(const std::filesystem::path &path) {
            const auto pathText = stdc::path::to_utf8(path);
            std::ifstream file(path, std::ios::binary);
            if (!file.is_open()) {
                return srt::Error(otter::AnalysisError::ModelFailed,
                                  "cannot read the alignment the tifa CLI wrote: " + pathText);
            }
            GridTiers tiers;
            std::string tierName;
            // The tier the pending triple belongs to, remembered when the triple starts: the next
            // tier's header arrives before its own first triple flushes the previous tier's last
            // one.
            std::string pendingTier;
            // Whether an interval of the current tier is open. A tier states its own xmin and xmax
            // in its header, and those lines are not an interval. Only a triple that follows a
            // line starting with intervals [ is one.
            bool inInterval = false;
            std::optional<double> xmin;
            std::optional<double> xmax;
            std::string text;
            bool sawText = false;
            std::string failure;
            const auto flush = [&]() -> bool {
                if (!xmin && !xmax && !sawText) {
                    return true;
                }
                if (!xmin || !xmax || !sawText) {
                    failure = "an interval does not have its xmin, xmax and text";
                    return false;
                }
                if (pendingTier.empty()) {
                    failure = "an interval is outside a named tier";
                    return false;
                }
                if (*xmin < 0 || *xmax < *xmin) {
                    failure = "an interval has negative or reversed bounds";
                    return false;
                }
                GridInterval interval{*xmin, *xmax, text};
                std::vector<GridInterval> *target = nullptr;
                if (pendingTier == "texts") {
                    target = &tiers.texts;
                } else if (pendingTier == "phones") {
                    target = &tiers.phones;
                }
                if (target != nullptr) {
                    if (!target->empty() && *xmin < target->back().end) {
                        failure = "intervals overlap or are out of order within a tier";
                        return false;
                    }
                    target->push_back(std::move(interval));
                }
                xmin.reset();
                xmax.reset();
                text.clear();
                sawText = false;
                return true;
            };
            // The tool writes one field per line. A bound on one line keeps a malformed file from
            // being read without end, and a line past it is refused rather than truncated.
            constexpr std::size_t MAXIMUM_LINE_LENGTH = 64 * 1024;
            std::string line;
            while (true) {
                line.clear();
                bool tooLong = false;
                bool ended = false;
                while (true) {
                    const int byte = file.get();
                    if (byte == std::char_traits<char>::eof()) {
                        ended = line.empty();
                        break;
                    }
                    if (byte == '\n') {
                        break;
                    }
                    if (line.size() >= MAXIMUM_LINE_LENGTH) {
                        tooLong = true;
                        break;
                    }
                    line.push_back(static_cast<char>(byte));
                }
                if (ended) {
                    break;
                }
                if (tooLong) {
                    failure = "a line is longer than the parser accepts";
                    break;
                }
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                std::string_view view(line);
                // The fields are matched at the start of the line, after its indentation: a field
                // name that merely occurs inside another field's value, quoted text above all, is
                // not a field.
                const auto first = view.find_first_not_of(" \t");
                if (first != std::string_view::npos) {
                    view.remove_prefix(first);
                }
                const auto begins = [&view](std::string_view field) {
                    return view.rfind(field, 0) == 0;
                };
                const auto number = [](std::string_view field, double &out) {
                    const auto first = field.find_first_not_of(" \t\r\n");
                    if (first == std::string_view::npos) {
                        return false;
                    }
                    const auto last = field.find_last_not_of(" \t\r\n");
                    field = field.substr(first, last - first + 1);
                    double value = 0;
                    const auto parsed =
                        std::from_chars(field.data(), field.data() + field.size(), value);
                    if (parsed.ec != std::errc() || parsed.ptr != field.data() + field.size() ||
                        !std::isfinite(value)) {
                        return false;
                    }
                    out = value;
                    return true;
                };
                if (begins("name = ")) {
                    if (!flush()) {
                        break;
                    }
                    inInterval = false;
                    const auto begin = view.find('"');
                    const auto end = view.rfind('"');
                    tierName = begin != std::string_view::npos && end != begin
                                   ? std::string(view.substr(begin + 1, end - begin - 1))
                                   : std::string();
                } else if (begins("intervals [")) {
                    // A new interval of one tier starts. The triple before it is complete.
                    if (!flush()) {
                        break;
                    }
                    inInterval = true;
                } else if (!inInterval) {
                    // The tier header and the file header state xmin and xmax as well, and neither
                    // is an interval of anything.
                    continue;
                } else if (begins("xmin = ")) {
                    pendingTier = tierName;
                    double value = 0;
                    if (!number(view.substr(view.find('=') + 1), value)) {
                        failure = "an xmin is not a finite number";
                        break;
                    }
                    xmin = value;
                } else if (begins("xmax = ")) {
                    double value = 0;
                    if (!number(view.substr(view.find('=') + 1), value)) {
                        failure = "an xmax is not a finite number";
                        break;
                    }
                    xmax = value;
                } else if (begins("text = ")) {
                    const auto begin = view.find('"');
                    const auto end = view.rfind('"');
                    if (begin == std::string_view::npos || end == begin) {
                        failure = "a text value is not quoted";
                        break;
                    }
                    sawText = true;
                    text = std::string(view.substr(begin + 1, end - begin - 1));
                }
            }
            if (failure.empty() && file.bad()) {
                failure = "the file could not be read";
            }
            if (failure.empty()) {
                (void) flush();
            }
            if (!failure.empty()) {
                return srt::Error(otter::AnalysisError::ModelFailed,
                                  "the alignment the tifa CLI wrote is malformed: " + failure +
                                      ": " + pathText);
            }
            if (tiers.texts.empty() && tiers.phones.empty()) {
                return srt::Error(otter::AnalysisError::ModelFailed,
                                  "the alignment the tifa CLI wrote holds no tiers: " + pathText);
            }
            if (tiers.texts.empty() || tiers.phones.empty()) {
                const char *missing = tiers.texts.empty() ? "texts" : "phones";
                return srt::Error(otter::AnalysisError::ModelFailed,
                                  std::string("the alignment the tifa CLI wrote holds no ") +
                                      missing + " intervals: " + pathText);
            }
            return tiers;
        }

        class TifaGgmlExecutive : public AlignApi::Executive {
        public:
            TifaGgmlExecutive(srt::InferenceSpec &spec, const TifaGgmlConfiguration &configuration,
                              const AlignApi::Exports &schema)
                : Executive(spec), m_configuration(configuration), m_schema(schema) {
            }

            ~TifaGgmlExecutive() override {
                // The body runs the tool, so an execution still in flight has to be stopped and
                // waited out before the members of this derived part are destroyed, before the base
                // part and with it the task.
                (void) quit();
                (void) wait();
            }

        protected:
            // Requests cancellation of the running execution. The tool itself is killed by the
            // execution thread, which reads the stop request before each wait slice. A kill from
            // here would have to take the lock that the slices hold, and the holder wins the
            // relock on Linux every time, which postpones the kill without limit.
            srt::Expected<void> quit() override {
                (void) Executive::quit();
                return srt::Expected<void>();
            }

            srt::Expected<std::unique_ptr<AlignApi::Result>>
                run(const AlignApi::StartInput &input) override {
                const auto &audio = input.audio;
                auto prepared = otter::PreparedSamples::prepare(
                    audio, m_schema.sampleRate, m_schema.channelCount, m_schema.maxSegmentDuration);
                if (!prepared) {
                    return prepared.takeError();
                }
                const auto &waveform = prepared.take();
                if (waveform.empty()) {
                    return srt::Error(srt::Error::InvalidArgument, "the span carries no audio");
                }

                // An aligner that is not told what to look for has nothing to align: answering with
                // a transcription instead would be a different contract.
                if (input.lyrics.empty()) {
                    return srt::Error(
                        srt::Error::InvalidArgument,
                        "an alignment needs to know what is sung, and lyrics is empty");
                }

                const std::string language = input.language.value_or(m_schema.defaultLanguage);
                if (language.empty()) {
                    return srt::Error(
                        srt::Error::InvalidArgument,
                        "this package declares no default language, so the caller has to "
                        "name one");
                }
                // The scheme specifies the notation of the result's phonemes. A language may be
                // declared with several schemes, in which case the caller must specify the scheme.
                const AlignApi::LanguageInfo *entry = nullptr;
                for (const auto &candidate : m_schema.languages) {
                    if (candidate.language != language ||
                        (input.scheme && candidate.scheme != *input.scheme)) {
                        continue;
                    }
                    if (entry != nullptr) {
                        return srt::Error(
                            srt::Error::InvalidArgument,
                            "this package declares " + language +
                                " with more than one scheme, so the caller must specify "
                                "a scheme");
                    }
                    entry = &candidate;
                }
                if (entry == nullptr) {
                    return srt::Error(
                        srt::Error::InvalidArgument,
                        "the caller asked for the language " + language +
                            (input.scheme ? " with the scheme " + *input.scheme : "") +
                            ", which this model cannot align");
                }
                const auto code = m_configuration.languages.find(language);
                if (code == m_configuration.languages.end()) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "this package carries no engine language for " + language);
                }

                // The engine detects no non-speech sound of its own, so there is nothing to switch
                // on and nothing a request for one could mean. A caller asking for a label would
                // otherwise be told that none was found, which it cannot tell from there being
                // none.
                if (!input.nonSpeechPhonemes.empty()) {
                    return srt::Error(srt::Error::InvalidArgument,
                                      "the caller asked for the non-speech phoneme " +
                                          input.nonSpeechPhonemes.front() +
                                          ", which this model cannot report");
                }

                const auto report = [this, &input](double value) {
                    if (input.progress && !input.progress(value)) {
                        // The callback answered that the execution does not continue, so the stop
                        // is requested here and the calls to checkCancelled() below report it.
                        (void) stop();
                    }
                };
                report(0);
                if (auto stopped = checkCancelled(); !stopped) {
                    return stopped.takeError();
                }

                // The tool call covers the G2P, the spectrogram, the model and the decode, and
                // offers no way in for a stop request, so the execution reports its progress in few
                // points and a stop that arrives during the call terminates the tool.
                auto produced = align(waveform, input.lyrics, code->second);
                if (!produced) {
                    return produced.takeError();
                }
                report(0.7);
                if (auto stopped = checkCancelled(); !stopped) {
                    return stopped.takeError();
                }

                // Onto the words the caller wrote, and onto the host's timeline.
                const double length = audio.duration();
                auto words = place(produced.take(), entry->phonemes, length, audio.startTime);
                if (!words) {
                    return words.takeError();
                }

                auto result = std::make_unique<AlignApi::Result>();
                result->language = entry->language;
                result->scheme = entry->scheme;
                result->words = words.take();
                report(1);
                return result;
            }

        private:
            // Returns whether a stop has been requested for the current execution.
            srt::Expected<void> checkCancelled() const {
                if (cancelled()) {
                    return otter::cancelledError();
                }
                return srt::Expected<void>();
            }

            // Runs the tool over one span and reads back the alignment it wrote.
            //
            // The span and the lyrics travel as files of a scratch directory that is removed when
            // the execution is over. The tool reports the failures of its own layer through its
            // exit code and its standard error, which goes to the host's. A tool that died mid-run
            // is reported as a model failure, unless the execution was canceled, whose stop is the
            // reason it died.
            srt::Expected<GridTiers> align(const otter::PreparedSamples &waveform,
                                           const std::string &lyrics,
                                           const std::string &engineCode) {
                auto scratch = otter::ggml::makeScratchDirectory("otter-tifa-ggml");
                if (!scratch) {
                    return scratch.takeError();
                }
                const auto directory = scratch.take();
                const auto spanFile = directory / (std::string(SPAN_STEM) + ".wav");
                const auto lyricsFile = directory / "lyrics.txt";
                auto wrote = otter::ggml::writeWav(spanFile, {waveform.begin(), waveform.end()},
                                                   m_schema.sampleRate);
                if (wrote) {
                    wrote = [&] {
                        std::ofstream file(lyricsFile, std::ios::binary);
                        if (!file.is_open()) {
                            return srt::Expected<void>(
                                srt::Error(srt::Error::FileNotOpen,
                                           "cannot write " + stdc::path::to_utf8(lyricsFile)));
                        }
                        if (!lyrics.empty()) {
                            file.write(lyrics.data(), static_cast<std::streamsize>(lyrics.size()));
                        }
                        file.close();
                        if (!file) {
                            return srt::Expected<void>(
                                srt::Error(srt::Error::FileNotOpen,
                                           "cannot write " + stdc::path::to_utf8(lyricsFile)));
                        }
                        return srt::Expected<void>();
                    }();
                }
                if (!wrote) {
                    otter::ggml::removeScratchDirectory(directory);
                    return wrote.takeError();
                }

                std::vector<std::string> commandLine = {stdc::path::to_utf8(m_configuration.cli),
                                                        "align", stdc::path::to_utf8(spanFile),
                                                        "-m",
                                                        stdc::path::to_utf8(m_configuration.model)};
                commandLine.insert(commandLine.end(),
                                   {"--text-file", stdc::path::to_utf8(lyricsFile)});
                if (!engineCode.empty()) {
                    commandLine.insert(commandLine.end(), {"-l", engineCode});
                }
                if (!m_configuration.dictionaries.empty()) {
                    commandLine.insert(
                        commandLine.end(),
                        {"--dict-dir", stdc::path::to_utf8(m_configuration.dictionaries)});
                }
                commandLine.insert(commandLine.end(),
                                   {"--skip-handling", "omit", "--output-formats", "textgrid", "-o",
                                    stdc::path::to_utf8(directory)});
                srt::Expected<void> spawned;
                if (auto code = runTool(commandLine); !code) {
                    spawned = code.takeError();
                } else if (code.take() != 0) {
                    spawned = srt::Error(otter::AnalysisError::ModelFailed,
                                         "the tifa CLI exited with an error; its notes are on the "
                                         "host's standard error");
                }
                if (!spawned) {
                    otter::ggml::removeScratchDirectory(directory);
                    if (cancelled()) {
                        return otter::cancelledError();
                    }
                    return spawned.takeError();
                }

                auto tiers = readTextGrid(directory / (std::string(SPAN_STEM) + ".TextGrid"));
                otter::ggml::removeScratchDirectory(directory);
                return tiers;
            }

            // Turns the tool's two tiers into the words the contract asks for.
            //
            // The decode places tokens, not words: one word may be several phonemes, and the
            // stretch of audio the decode attributed to no token belongs to no word at all. The
            // texts tier already gathers the phones back onto the word they were written for, so
            // the placement walks the word intervals in order and reads the phones each one holds,
            // and every stretch between two words, the ends of the span included, becomes a word of
            // its own carrying the declaration's silence label. That is what makes the result cover
            // the span: a host that wants only what was sung filters on that label rather than
            // reconstructing the gaps.
            srt::Expected<std::vector<AlignApi::WordInfo>>
                place(const GridTiers &tiers, const std::vector<std::string> &declaredPhonemes,
                      double length, double anchor) const {
                // The words of the result, in the order the texts tier wrote them. An interval the
                // tool left empty is a stretch of no word, which the silence below fills. An
                // interval its phones did not reach is a word of no audio, which is dropped,
                // because the contract has no way to express a word of no length.
                struct Word {
                    std::string text;
                    std::vector<const GridInterval *> phones;
                };
                std::vector<Word> words;
                for (const auto &interval : tiers.texts) {
                    if (interval.text.empty()) {
                        continue;
                    }
                    Word word{interval.text, {}};
                    for (const auto &phone : tiers.phones) {
                        // A phone belongs to the word whose interval holds its middle. The tool
                        // tiles each word with its own phones, so the middle never straddles two of
                        // them.
                        const double middle = (phone.start + phone.end) / 2;
                        if (interval.start <= middle && middle <= interval.end) {
                            if (phone.start < interval.start || phone.end > interval.end) {
                                return srt::Error(
                                    otter::AnalysisError::ModelFailed,
                                    "the alignment the tifa CLI wrote has a phone outside its "
                                    "word");
                            }
                            if (std::find(declaredPhonemes.begin(), declaredPhonemes.end(),
                                          phone.text) == declaredPhonemes.end()) {
                                return srt::Error(otter::AnalysisError::ModelFailed,
                                                  "the alignment the tifa CLI wrote uses the "
                                                  "undeclared phoneme " +
                                                      phone.text);
                            }
                            word.phones.push_back(&phone);
                        }
                    }
                    if (!word.phones.empty()) {
                        words.push_back(std::move(word));
                    }
                }

                std::vector<AlignApi::WordInfo> placed;
                bool placedWord = false;
                const auto silence = [this, &placed](double from, double to) {
                    AlignApi::WordInfo gap;
                    gap.text = m_schema.silenceLabel;
                    gap.start = from;
                    gap.duration = to - from;
                    // The label of an inserted segment is one of the declared phonemes, and the
                    // contract expects the phonemes of a word to cover it exactly, with the label
                    // of the segment in PhoneInfo::text.
                    gap.phones.push_back({m_schema.silenceLabel, from, to - from});
                    placed.push_back(std::move(gap));
                };
                const auto refusesGaps = [this]() {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "this package declares no silence label, so it cannot report "
                                      "what the model placed no word over");
                };

                double frontier = 0;
                for (const auto &word : words) {
                    // The word keeps the frames its phones took, trimmed to the span: a decode may
                    // reach past the audio, and a word that ended past the span would claim time
                    // the caller never handed over.
                    const auto start = std::max(word.phones.front()->start, frontier);
                    const auto end = std::min(word.phones.back()->end, length);
                    if (end <= start) {
                        continue;
                    }
                    if (start > frontier) {
                        if (m_schema.silenceLabel.empty()) {
                            return refusesGaps();
                        }
                        silence(frontier, start);
                    }

                    AlignApi::WordInfo info;
                    info.text = word.text;
                    info.start = start;
                    info.duration = end - start;
                    // The phones cover the word exactly: each one runs to where the next begins,
                    // and the last to the end of the word.
                    std::vector<double> edges;
                    edges.reserve(word.phones.size() + 1);
                    edges.push_back(start);
                    for (std::size_t index = 1; index < word.phones.size(); ++index) {
                        edges.push_back(std::min(std::max(word.phones[index]->start, start), end));
                    }
                    edges.push_back(end);
                    for (std::size_t index = 0; index < word.phones.size(); ++index) {
                        if (edges[index + 1] <= edges[index]) {
                            continue;
                        }
                        AlignApi::PhoneInfo phone;
                        phone.text = word.phones[index]->text;
                        phone.start = edges[index];
                        phone.duration = edges[index + 1] - edges[index];
                        info.phones.push_back(std::move(phone));
                    }
                    if (info.phones.empty()) {
                        continue;
                    }
                    placed.push_back(std::move(info));
                    placedWord = true;
                    frontier = end;
                }

                // A result of nothing but silence would claim that no word was sung, which is not
                // an alignment of the lyrics the caller gave.
                if (!placedWord) {
                    return srt::Error(otter::AnalysisError::ModelFailed,
                                      "the alignment the tifa CLI wrote placed no word inside the "
                                      "span");
                }
                if (frontier < length) {
                    if (m_schema.silenceLabel.empty()) {
                        return refusesGaps();
                    }
                    silence(frontier, length);
                }

                // Onto the host's timeline, once: everything above is relative to the span the
                // model was given, and the contract's times are absolute.
                for (auto &word : placed) {
                    word.start += anchor;
                    for (auto &phone : word.phones) {
                        phone.start += anchor;
                    }
                }
                return placed;
            }

            // Runs the tool to its end and returns its exit code, which a kill of a stop ends as
            // well. The process is reaped on this thread, whether the tool finished, failed or was
            // killed.
            srt::Expected<int> runTool(const std::vector<std::string> &commandLine) {
                auto process = std::make_unique<stdc::Popen>();
                process->args(commandLine)
                    .standardInput(stdc::Popen::DeviceNull)
                    .standardOutput(stdc::Popen::DeviceNull);
                otter::ggml::prepareEngine(*process);
                if (!process->start()) {
                    return srt::Error(process->errorCode(),
                                      "cannot spawn the tifa CLI: " + process->errorMessage());
                }
                m_active = std::move(process);
                {
                    // A stop that arrived before the tool existed had nothing to kill, so the tool
                    // of a canceled execution is killed as soon as it is held.
                    if (cancelled()) {
                        (void) m_active->kill();
                    }
                }

                // The wait is made in slices so that a stop is noticed between two of them and
                // kills the tool.
                std::optional<int> code;
                std::error_code failure;
                while (!code && !failure) {
                    if (cancelled()) {
                        (void) m_active->kill();
                    }
                    if (m_active->wait(WaitSlice)) {
                        code = m_active->returnCode();
                    } else if (m_active->errorCode() &&
                               m_active->errorCode() != std::errc::timed_out) {
                        failure = m_active->errorCode();
                    }
                }

                auto finished = std::move(m_active);
                if (!code) {
                    return srt::Error(failure,
                                      "cannot wait for the tifa CLI: " + finished->errorMessage());
                }
                return *code;
            }

            // The length in milliseconds of one slice of the wait for the tool, which bounds how
            // long a stop waits for the tool to be killed.
            static constexpr int WaitSlice = 50;

            // The tool of the execution in flight, if any. The execution thread alone starts,
            // waits for, kills and reaps it.
            std::unique_ptr<stdc::Popen> m_active;

            // Owned by the spec, which outlives every executive created from it.
            const TifaGgmlConfiguration &m_configuration;
            const AlignApi::Exports &m_schema;
        };

        srt::Expected<srt::JsonValue> parseJsonObject(const std::string &text,
                                                      const std::string &what) {
            stdc::json::ParseError error;
            auto value = stdc::json::Value::fromJson(text, false, &error);
            if (error || !value.isObject()) {
                return srt::Error(srt::Error::InvalidFormat, what + " is not a JSON object");
            }
            return value;
        }

        std::string joinLabels(const std::vector<std::string> &labels) {
            std::string result = "[";
            for (std::size_t index = 0; index < labels.size(); ++index) {
                if (index != 0) {
                    result += ", ";
                }
                result += labels[index];
            }
            result += "]";
            return result;
        }

        // Compares the declared audio format, language codes and phoneme lists with the model's
        // own metadata. A declaration that disagrees would make the engine run on another audio
        // format or on another language than the exports promise, which its answer would not
        // reveal, so the analyzer is refused instead.
        srt::Expected<void> checkModel(const TifaGgmlConfiguration &configuration,
                                       const AlignApi::Exports &schema) {
            auto metadata = otter::ggml::GgufMetadata::read(configuration.model);
            if (!metadata) {
                return metadata.takeError().withContext("cannot read the tifa model " +
                                                        stdc::path::to_utf8(configuration.model));
            }
            auto rate = metadata->integer("tifa.features.audio_sample_rate");
            if (!rate) {
                return rate.takeError();
            }
            if (*rate <= 0 || *rate > std::numeric_limits<int>::max()) {
                return srt::Error(srt::Error::InvalidFormat, "the tifa model states an invalid "
                                                             "tifa.features.audio_sample_rate");
            }
            if (*rate != schema.sampleRate) {
                return srt::Error(srt::Error::InvalidFormat, "the exports declare sampleRate " +
                                                                 std::to_string(schema.sampleRate) +
                                                                 ", but the tifa model runs at " +
                                                                 std::to_string(*rate) + " Hz");
            }
            auto hopSize = metadata->integer("tifa.features.hop_size");
            if (!hopSize) {
                return hopSize.takeError();
            }
            if (*hopSize <= 0) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the tifa model states an invalid tifa.features.hop_size");
            }
            auto vocabularyText = metadata->string("tifa.vocab.json");
            if (!vocabularyText) {
                return vocabularyText.takeError();
            }
            const auto jsonText = vocabularyText.take();
            auto parsed = parseJsonObject(jsonText, "the tifa model's tifa.vocab.json");
            if (!parsed) {
                return parsed.takeError();
            }
            const auto object = parsed->toObject();
            const auto symbols = object.find("symbols");
            if (symbols == object.end()) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the tifa model's tifa.vocab.json carries no symbols");
            }
            std::map<std::string, std::vector<std::string>> prefixed;
            std::set<std::string> shared;
            const auto collect = [&prefixed, &shared](const std::string &symbol) {
                if (symbol == "<unused>") {
                    return;
                }
                const auto separator = symbol.find('/');
                if (separator != std::string::npos && separator + 1 < symbol.size()) {
                    prefixed[symbol.substr(0, separator)].push_back(symbol.substr(separator + 1));
                } else {
                    shared.insert(symbol);
                }
            };
            if (symbols->second.isObject()) {
                for (const auto &[symbol, number] : symbols->second.toObject()) {
                    if (!number.isInt() || number.toInt() < 0 ||
                        number.toInt() > std::numeric_limits<int>::max()) {
                        return srt::Error(srt::Error::InvalidFormat,
                                          "the tifa model's vocabulary gives " + symbol +
                                              " a number that is not a non-negative integer");
                    }
                    collect(symbol);
                }
            } else if (symbols->second.isArray()) {
                for (const auto &symbol : symbols->second.toArray()) {
                    if (!symbol.isString()) {
                        return srt::Error(srt::Error::InvalidFormat,
                                          "the tifa model's vocabulary lists a symbol that is not "
                                          "a string");
                    }
                    collect(symbol.toString());
                }
            } else {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the tifa model's vocabulary symbols are neither an object nor "
                                  "an array");
            }
            for (auto &[code, labels] : prefixed) {
                std::sort(labels.begin(), labels.end());
                labels.erase(std::unique(labels.begin(), labels.end()), labels.end());
            }
            for (const auto &entry : schema.languages) {
                const auto code = configuration.languages.find(entry.language);
                if (code == configuration.languages.end()) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "the exports list the language " + entry.language +
                                          " but the configuration gives it no engine code");
                }
                const auto found = prefixed.find(code->second);
                if (found == prefixed.end() || found->second.empty()) {
                    return srt::Error(
                        srt::Error::InvalidFormat,
                        "the tifa model vocabulary knows no phoneme of the language " +
                            entry.language + " (" + code->second + ")");
                }
                const std::set<std::string> emitted(found->second.begin(), found->second.end());
                std::set<std::string> promised(entry.phonemes.begin(), entry.phonemes.end());
                std::vector<std::string> missing;
                for (const auto &label : emitted) {
                    if (promised.find(label) == promised.end()) {
                        missing.push_back(label);
                    }
                }
                std::vector<std::string> unknown;
                for (const auto &label : promised) {
                    if (emitted.find(label) == emitted.end() &&
                        shared.find(label) == shared.end()) {
                        unknown.push_back(label);
                    }
                }
                if (!missing.empty() || !unknown.empty()) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "the phonemes listed for " + entry.language +
                                          " differ from the tifa model vocabulary for " +
                                          code->second + ": not listed " + joinLabels(missing) +
                                          ", listed but unknown " + joinLabels(unknown));
                }
            }
            return srt::Expected<void>();
        }

        // The engine and the model are files the declaration names. A package whose files are
        // missing is one that cannot run, however sound its declaration looks, and the refusal
        // belongs here, where the analyzer is created, rather than at the first execution.
        srt::Expected<void> checkFiles(const TifaGgmlConfiguration &configuration) {
            std::error_code error;
            if (!std::filesystem::is_regular_file(configuration.cli, error)) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "cannot find the tifa CLI at " +
                                      stdc::path::to_utf8(configuration.cli));
            }
            if (!std::filesystem::is_regular_file(configuration.model, error)) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "cannot find the tifa model at " +
                                      stdc::path::to_utf8(configuration.model));
            }
            if (!configuration.dictionaries.empty() &&
                !std::filesystem::is_directory(configuration.dictionaries, error)) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "cannot find the G2P dictionaries at " +
                                      stdc::path::to_utf8(configuration.dictionaries));
            }
            return srt::Expected<void>();
        }

        srt::Expected<std::unique_ptr<TifaGgmlConfiguration>>
            readConfiguration(const srt::ContribSpec &spec) {
            const auto &value = spec.manifestConfiguration();
            if (!value.isObject()) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the tifa-ggml configuration must be an object");
            }
            const auto object = value.toObject();
            if (auto checked = otter::manifest::rejectUnknownKeys(
                    object, {"cli", "model", "dictionaries", "languages", "protocolVersion"},
                    "the tifa-ggml configuration");
                !checked) {
                return checked.takeError();
            }

            auto result = std::make_unique<TifaGgmlConfiguration>();

            const auto directory = spec.declarationPath().parent_path();
            const std::pair<const char *, std::filesystem::path TifaGgmlConfiguration::*> files[] =
                {
                    {"cli",   &TifaGgmlConfiguration::cli  },
                    {"model", &TifaGgmlConfiguration::model},
            };
            for (const auto &[key, member] : files) {
                const auto it = object.find(key);
                if (it == object.end()) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      std::string("the tifa-ggml configuration needs a ") + key);
                }
                auto path = otter::manifest::readPath(it->second, directory, key);
                if (!path) {
                    return path.takeError();
                }
                result.get()->*member = path.take();
            }

            if (const auto it = object.find("dictionaries"); it != object.end()) {
                auto path = otter::manifest::readPath(it->second, directory, "dictionaries");
                if (!path) {
                    return path.takeError();
                }
                result->dictionaries = path.take();
            }

            if (const auto it = object.find("languages"); it != object.end()) {
                if (!it->second.isObject()) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "languages must map identifiers to the engine's codes");
                }
                for (const auto &[name, code] : it->second.toObject()) {
                    if (name.empty()) {
                        return srt::Error(srt::Error::InvalidFormat,
                                          "a language identifier must not be empty");
                    }
                    auto text = otter::manifest::readString(code, "the code of " + name);
                    if (!text) {
                        return text.takeError();
                    }
                    result->languages.emplace(name, text.take());
                }
            }

            if (const auto it = object.find("protocolVersion"); it != object.end()) {
                auto number = otter::manifest::readPositiveInt(it->second, "protocolVersion");
                if (!number) {
                    return number.takeError();
                }
                const int version = number.take();
                if (version != SUPPORTED_PROTOCOL_VERSION) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "this tifa-ggml variant speaks engine protocol version " +
                                          std::to_string(SUPPORTED_PROTOCOL_VERSION) +
                                          ", and the configuration declares version " +
                                          std::to_string(version));
                }
                result->protocolVersion = version;
            }
            return result;
        }

    }

    srt::Expected<std::unique_ptr<srt::ContribExports>>
        TifaGgmlInterpreter::createExports(const srt::ContribSpec &spec) const {
        auto schema = AlignApi::Exports::read(spec);
        if (!schema) {
            return schema.takeError();
        }
        auto configuration = readConfiguration(spec);
        if (!configuration) {
            return configuration.takeError();
        }
        const auto &declared = **schema;
        const auto &wiring = **configuration;
        // The library checks the contract syntax. Whether this package can honor its
        // declaration is checked here, where both blocks are available. The model's own facts
        // live in its GGUF file, which package loading does not read. They are compared with the
        // declaration when an analyzer is created.
        if (declared.languages.empty()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the tifa-ggml variant aligns in a language, so the exports "
                              "must declare at least one");
        }
        if (declared.channelCount != 1) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the tifa-ggml variant feeds its model one channel, and the "
                              "exports declare " +
                                  std::to_string(declared.channelCount));
        }
        for (const auto &entry : declared.languages) {
            if (wiring.languages.find(entry.language) == wiring.languages.end()) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the exports list the language " + entry.language +
                                      " but the configuration gives it no engine code");
            }
        }
        // The engine detects no non-speech sound: it cannot report a breath or a cough, so
        // promising one would make a search that found nothing and a search that never ran the same
        // answer.
        if (!declared.nonSpeechPhonemes.empty()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the tifa-ggml model detects no non-speech sound, so the exports "
                              "cannot promise the phoneme " +
                                  declared.nonSpeechPhonemes.front());
        }
        return std::unique_ptr<srt::ContribExports>(schema.take().release());
    }

    srt::Expected<std::unique_ptr<srt::ContribConfiguration>>
        TifaGgmlInterpreter::createConfiguration(const srt::ContribSpec &spec) const {
        auto result = readConfiguration(spec);
        if (!result) {
            return result.takeError();
        }
        return std::unique_ptr<srt::ContribConfiguration>(result.take().release());
    }

    srt::Expected<std::unique_ptr<srt::InferenceExecutive>>
        TifaGgmlInterpreter::createInference(srt::InferenceSpec &spec,
                                             const srt::ContribImportOptions &,
                                             const srt::InferenceRuntimeOptions &) {
        const auto configuration =
            spec.configuration() ? spec.configuration()->as<TifaGgmlConfiguration>() : nullptr;
        const auto schema = spec.exports() ? spec.exports()->as<AlignApi::Exports>() : nullptr;
        if (configuration == nullptr || schema == nullptr) {
            return srt::Error(otter::AnalysisError::Internal,
                              "this declaration carries no tifa-ggml configuration");
        }
        auto checked = checkFiles(*configuration);
        if (!checked) {
            return checked.takeError();
        }
        auto model = checkModel(*configuration, *schema);
        if (!model) {
            return model.takeError();
        }
        return std::unique_ptr<srt::InferenceExecutive>(
            new TifaGgmlExecutive(spec, *configuration, *schema));
    }

}
