#include "KeyInterpreter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <synthrt/Support/Expected.h>
#include <synthrt/Support/Json.h>

#include <dsinfer/Core/Tensor.h>
#include <dsinfer/Inference/InferenceSession.h>

#include <otter/Analysis/AnalysisError.h>
#include <otter/Analysis/Provider/AnalysisInput.h>
#include <otter/Analysis/Provider/AnalysisInterpreter.h>
#include <otter/Api/Key/1/KeyApiL1.h>
#include <analysisutil/Cqt.h>
#include <analysisutil/ManifestValues.h>

#include <onnxutil/OnnxSupport.h>

namespace KeyApi = otter::Api::Key::L1;

namespace otter::k10 {

    namespace {

        // The rate the exported graph's front end samples at. A declaration stating another rate
        // would make the host prepare audio that the graph then reads at the wrong frequencies.
        constexpr int MODEL_SAMPLE_RATE = 22050;

        // The shortest span whose key the model establishes, in seconds. A shorter span reports an
        // error rather than the key of a few frames.
        constexpr int MINIMUM_SECONDS = 4;

        // The shortest transform the model establishes a key from, in frames. Its three pooling
        // layers halve the frame axis three times, and a pooling layer clamps an axis shorter than
        // its window to one element instead of failing: a graph fed a shorter span returns finite
        // logits that carry no key. The shortfall is therefore refused here, where it is known,
        // because the graph does not report it.
        constexpr int MINIMUM_FRAMES = 8;

        // The largest absolute sample of a span that counts as digital silence. The model has no
        // class for silence, so its logits over a silent window carry no key and the best class
        // would be arbitrary. The threshold is far below any recorded signal, so a quiet span still
        // reports the model's best candidate and only a digitally silent span reports none.
        constexpr double SILENCE_THRESHOLD = 1e-6;

        // The part of the transform that the exported graph reads: eight octaves of twenty-four
        // bins, starting after the four-semitone pad that the export keeps below its lowest
        // octave. The default layout of the transform has 208 bins, so the slice is the rows
        // [8, 200) and the rows [0, 8) and [200, 208) are dropped.
        constexpr int PAD_SEMI = 4;
        constexpr int BINS_PER_OCT = 24;
        constexpr int FEATURE_OCTAVES = 8;
        constexpr int FIRST_BIN = PAD_SEMI * (BINS_PER_OCT / 12);
        constexpr int FEATURE_ROWS = FEATURE_OCTAVES * BINS_PER_OCT;

        static_assert(FIRST_BIN + FEATURE_ROWS <= otter::cqt::Layout{}.bins,
                      "the feature rows have to lie inside the transform's bins");

        // The tensor names of the exported graph, which form the contract between this variant and
        // its model: the log-CQT feature matrix -> one logit per key.
        namespace tensors {

            constexpr char FEATURES[] = "features";
            constexpr char LOGITS[] = "logits";

        }

        // The configuration block of this variant: where the model is, the hop of the transform its
        // front end takes audio through, and what its output classes mean. The class order belongs
        // to the export, so a second export reuses this variant by declaring its own values instead
        // of shipping another interpreter.
        class K10Configuration : public srt::ContribConfiguration {
        public:
            K10Configuration() : srt::ContribConfiguration(Triplet) {
            }

            std::filesystem::path model;

            /// The samples between adjacent frames of the transform that the graph was exported
            /// against. Every other parameter of that transform is the default of
            /// otter::cqt::Layout, because the export computes its features with it.
            int hop = otter::cqt::Layout{}.hop;

            /// One entry per output class, each \c <tonic>/<mode>.
            std::vector<KeyApi::Candidate> labels;
        };

        // The twelve tonic spellings that a label may use. The contract spells every pitch class
        // as a sharp, so that two candidates for the same key compare equal.
        constexpr const char *TONICS[] = {"C",  "C#", "D",  "D#", "E",  "F",
                                          "F#", "G",  "G#", "A",  "A#", "B"};

        // Parses one "<tonic>/<mode>" label, or returns an error naming the entry.
        srt::Expected<KeyApi::Candidate> parseLabel(const std::string &label) {
            const auto slash = label.find('/');
            if (slash == std::string::npos) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the k10 labels are written <tonic>/<mode>, and one entry is \"" +
                                      label + "\"");
            }
            KeyApi::Candidate candidate;
            candidate.tonic = label.substr(0, slash);
            const auto found = std::find(std::begin(TONICS), std::end(TONICS), candidate.tonic);
            if (found == std::end(TONICS)) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the k10 label \"" + label + "\" names a tonic outside " +
                                      "C, C#, D, D#, E, F, F#, G, G#, A, A#, B");
            }
            const auto mode = label.substr(slash + 1);
            if (mode == "major") {
                candidate.mode = KeyApi::Mode::Major;
            } else if (mode == "minor") {
                candidate.mode = KeyApi::Mode::Minor;
            } else {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the k10 label \"" + label + "\" names the mode \"" + mode +
                                      "\" rather than major or minor");
            }
            return candidate;
        }

        // Runs one key analysis model.
        class KeyExecutive : public otter::onnx::OnnxExecutive<KeyApi::Executive> {
        public:
            KeyExecutive(srt::InferenceSpec &spec, std::unique_ptr<ds::InferenceSession> session,
                         const KeyApi::Exports &schema, const K10Configuration &configuration)
                : OnnxExecutive(spec), m_session(own(std::move(session))), m_schema(schema),
                  m_labels(configuration.labels) {
                m_layout.hop = configuration.hop;
            }

            ~KeyExecutive() override {
                (void) quit();
                (void) wait();
                closeSessions();
            }

        protected:
            srt::Expected<std::unique_ptr<KeyApi::Result>>
                run(const KeyApi::StartInput &input) override {
                auto prepared = otter::PreparedSamples::prepare(
                    input.audio, m_schema.sampleRate, m_schema.channelCount,
                    m_schema.maxSegmentDuration);
                if (!prepared) {
                    return prepared.takeError();
                }
                const auto samples = prepared.take();

                const auto minimum = static_cast<std::size_t>(MINIMUM_SECONDS * m_schema.sampleRate);
                if (samples.size() < minimum) {
                    return srt::Error(
                        srt::Error::InvalidArgument,
                        "a key analysis needs at least " + std::to_string(MINIMUM_SECONDS) +
                            " s of audio; the span is " +
                            std::to_string(static_cast<double>(samples.size()) /
                                           m_schema.sampleRate) +
                            " s");
                }

                if (input.progress && !input.progress(0)) {
                    (void) stop();
                }
                if (auto stopped = checkCancelled(); !stopped) {
                    return stopped.takeError();
                }

                const auto frames = otter::cqt::frameCount(samples.size(), m_layout);
                if (frames < static_cast<std::size_t>(MINIMUM_FRAMES)) {
                    return srt::Error(
                        srt::Error::InvalidArgument,
                        "a key analysis needs at least " + std::to_string(MINIMUM_FRAMES) +
                            " transform frames; the span yields " + std::to_string(frames));
                }

                bool silent = true;
                for (const auto sample : samples) {
                    if (!(std::abs(static_cast<double>(sample)) < SILENCE_THRESHOLD)) {
                        silent = false;
                        break;
                    }
                }

                auto result = std::make_unique<KeyApi::Result>();
                if (!silent) {
                    otter::onnx::Tensors inputs;
                    // The graph takes the log-CQT features of the span rather than the samples: it
                    // was exported after the transform, with that transform's default parameters
                    // and the hop of the declaration.
                    const auto magnitude =
                        otter::cqt::magnitude(samples.data(), samples.size(), m_layout);
                    if (magnitude.size() != static_cast<std::size_t>(m_layout.bins) * frames) {
                        return srt::Error(
                            srt::Error::InvalidArgument,
                            "the k10 front end produced no transform frame for the span");
                    }
                    // The rows [FIRST_BIN, FIRST_BIN + FEATURE_ROWS) of the transform, with the
                    // logarithm of each magnitude: the export computes these features before its
                    // first convolution, so the graph reads them instead. The transform is laid
                    // out bin first, which is the row-major order of this tensor.
                    std::vector<float> features(static_cast<std::size_t>(FEATURE_ROWS) * frames);
                    for (std::size_t row = 0; row < static_cast<std::size_t>(FEATURE_ROWS);
                         ++row) {
                        const auto *source =
                            magnitude.data() + (static_cast<std::size_t>(FIRST_BIN) + row) * frames;
                        auto *target = features.data() + row * frames;
                        for (std::size_t frame = 0; frame < frames; ++frame) {
                            target[frame] = std::log1p(source[frame]);
                        }
                    }
                    auto tensor = ds::Tensor::createFromView<float>(
                        {1, 1, FEATURE_ROWS, static_cast<std::int64_t>(frames)},
                        stdc::array_view<float>(features.data(), features.size()));
                    if (!tensor) {
                        return tensor.takeError();
                    }
                    inputs[tensors::FEATURES] = tensor.take();
                    auto ran =
                        runModel(*m_session, std::move(inputs), {tensors::LOGITS}, "k10 model");
                    if (!ran) {
                        return ran.takeError();
                    }
                    const auto outputs = ran.take();
                    auto logits =
                        otter::onnx::readFloats(outputs.at(tensors::LOGITS), tensors::LOGITS);
                    if (!logits) {
                        return logits.takeError();
                    }
                    const auto values = logits.take();

                    if (values.size() != m_labels.size()) {
                        return srt::Error(AnalysisError::ModelMismatch,
                                          "the k10 model reports " + std::to_string(values.size()) +
                                              " classes, and its declaration labels " +
                                              std::to_string(m_labels.size()));
                    }
                    // A model that divides by a silent window can report a value that is not a
                    // finite number. It is refused instead of being sorted, because a NaN compares
                    // neither greater nor smaller and would make the order arbitrary.
                    for (const auto value : values) {
                        if (!std::isfinite(value)) {
                            return srt::Error(AnalysisError::ModelMismatch,
                                              "the k10 model reported a value that is not finite");
                        }
                    }

                    const auto best = *std::max_element(values.begin(), values.end());
                    double total = 0;
                    std::vector<double> weights(values.size(), 0.0);
                    for (std::size_t i = 0; i < values.size(); ++i) {
                        weights[i] = std::exp(static_cast<double>(values[i]) - best);
                        total += weights[i];
                    }

                    std::vector<std::size_t> order(values.size());
                    for (std::size_t i = 0; i < order.size(); ++i) {
                        order[i] = i;
                    }
                    std::stable_sort(order.begin(), order.end(),
                                     [&values](std::size_t left, std::size_t right) {
                                         return values[left] > values[right];
                                     });

                    result->key = m_labels[order.front()];
                    result->key.confidence = weights[order.front()] / total;
                    const auto wanted =
                        static_cast<std::size_t>(std::max(m_schema.alternatives, 0));
                    for (std::size_t i = 1;
                         i < order.size() && result->alternatives.size() < wanted; ++i) {
                        auto candidate = m_labels[order[i]];
                        candidate.confidence = weights[order[i]] / total;
                        result->alternatives.push_back(std::move(candidate));
                    }
                }

                if (input.progress && !input.progress(1)) {
                    (void) stop();
                }
                if (auto stopped = checkCancelled(); !stopped) {
                    return stopped.takeError();
                }
                return result;
            }

        private:
            ds::InferenceSession *m_session = nullptr;
            const KeyApi::Exports &m_schema;
            std::vector<KeyApi::Candidate> m_labels;
            otter::cqt::Layout m_layout;
        };

    }

    srt::Expected<std::unique_ptr<srt::ContribExports>>
        KeyInterpreter::createExports(const srt::ContribSpec &spec) const {
        auto read = KeyApi::Exports::read(spec);
        if (!read) {
            return read.takeError();
        }
        auto schema = read.take();
        if (schema->sampleRate != MODEL_SAMPLE_RATE) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the k10 variant runs at " + std::to_string(MODEL_SAMPLE_RATE) +
                                  " Hz; the exports declare " +
                                  std::to_string(schema->sampleRate));
        }
        if (schema->channelCount != 1) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the k10 variant feeds its model one channel, and the exports "
                              "declare " +
                                  std::to_string(schema->channelCount));
        }
        return std::unique_ptr<srt::ContribExports>(schema.release());
    }

    srt::Expected<std::unique_ptr<srt::ContribConfiguration>>
        KeyInterpreter::createConfiguration(const srt::ContribSpec &spec) const {
        const auto &value = spec.manifestConfiguration();
        if (!value.isObject()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the k10 configuration must be an object");
        }
        const auto object = value.toObject();
        if (auto checked = otter::manifest::rejectUnknownKeys(
                object, {"model", "labels", "hop"}, "the k10 configuration");
            !checked) {
            return checked.takeError();
        }

        auto result = std::make_unique<K10Configuration>();
        if (auto read = otter::onnx::readPaths(object, spec.declarationPath().parent_path(),
                                               {
                                                   {"model", &result->model}
        },
                                               {"model"}, "the k10 configuration");
            !read) {
            return read.takeError();
        }

        // The hop belongs to the export, and every other parameter of the transform is the default
        // of otter::cqt::Layout, which the export computes its features with. A declaration that
        // states the hop lets a second export reuse this variant unchanged; one that omits it gets
        // the hop of the reference export.
        const auto number = [&object](const char *key, int &target) -> srt::Expected<void> {
            const auto it = object.find(key);
            if (it == object.end()) {
                return srt::Expected<void>();
            }
            auto read = otter::manifest::readPositiveInt(it->second, key);
            if (!read) {
                return read.takeError();
            }
            target = read.take();
            return srt::Expected<void>();
        };
        if (auto read = number("hop", result->hop); !read) {
            return read.takeError();
        }

        const auto labels = object.find("labels");
        if (labels == object.end()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the k10 configuration needs the labels of its output classes");
        }
        auto names = otter::manifest::readStringList(labels->second, "labels");
        if (!names) {
            return names.takeError();
        }
        for (const auto &name : names.take()) {
            auto parsed = parseLabel(name);
            if (!parsed) {
                return parsed.takeError();
            }
            auto candidate = parsed.take();
            for (const auto &existing : result->labels) {
                if (existing.tonic == candidate.tonic && existing.mode == candidate.mode) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "the k10 configuration repeats the label \"" + name + "\"");
                }
            }
            result->labels.push_back(std::move(candidate));
        }
        if (result->labels.empty()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the k10 configuration needs at least one label");
        }
        return std::unique_ptr<srt::ContribConfiguration>(result.release());
    }

    srt::Expected<std::unique_ptr<srt::InferenceExecutive>> KeyInterpreter::createInference(
        srt::InferenceSpec &spec, const srt::ContribImportOptions &,
        const srt::InferenceRuntimeOptions &) {
        const auto configuration =
            spec.configuration() ? spec.configuration()->as<K10Configuration>() : nullptr;
        const auto schema = spec.exports() ? spec.exports()->as<KeyApi::Exports>() : nullptr;
        if (configuration == nullptr || schema == nullptr) {
            return srt::Error(AnalysisError::Internal,
                              "this declaration carries no k10 configuration");
        }
        auto session = otter::onnx::openSession(spec, configuration->model, "k10 model");
        if (!session) {
            return session.takeError();
        }
        return std::unique_ptr<srt::InferenceExecutive>(
            new KeyExecutive(spec, session.take(), *schema, *configuration));
    }

}
