#include "BeatThisInterpreter.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <limits>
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
#include <otter/Api/Tempo/1/TempoApiL1.h>
#include <analysisutil/ManifestValues.h>
#include <analysisutil/TempoPost.h>

#include <onnxutil/OnnxSupport.h>

#include "BeatThisOutput.h"

namespace TempoApi = otter::Api::Tempo::L1;

namespace otter::beatthis {

    namespace {

        // The rate the graph's front end samples at. A declaration stating another rate would make
        // the host prepare audio that the graph then places at the wrong positions in time.
        constexpr int MODEL_SAMPLE_RATE = 22050;

        // The shortest span that establishes a beat grid, in seconds. A shorter span reports an
        // error instead of a tempo that a handful of frames cannot support.
        constexpr int MINIMUM_SECONDS = 4;

        // The tensor names of the exported graph, which form the contract between this variant and
        // its model: audio -> beat logits, downbeat logits.
        namespace tensors {

            constexpr char AUDIO[] = "audio";
            constexpr char BEATS[] = "beat_logits";
            constexpr char DOWNBEATS[] = "downbeat_logits";

        }

        // The configuration block of this variant. The audio format is a contract fact and is
        // declared in exports; everything here belongs to the export: where the model is and with
        // which frame and sample counts its graph was trained.
        class BeatThisConfiguration : public srt::ContribConfiguration {
        public:
            BeatThisConfiguration() : srt::ContribConfiguration(Triplet) {
            }

            std::filesystem::path model;
            tempo::Chunking chunking;
            tempo::Post post;
        };

        // Runs one beat tracking model over a span of audio.
        class BeatThisExecutive : public otter::onnx::OnnxExecutive<TempoApi::Executive> {
        public:
            BeatThisExecutive(srt::InferenceSpec &spec,
                              std::unique_ptr<ds::InferenceSession> session,
                              const TempoApi::Exports &schema, const tempo::Chunking &chunking,
                              const tempo::Post &post)
                : OnnxExecutive(spec), m_session(own(std::move(session))), m_schema(schema),
                  m_chunking(chunking), m_post(post) {
            }

            ~BeatThisExecutive() override {
                (void) quit();
                (void) wait();
                closeSessions();
            }

        protected:
            srt::Expected<std::unique_ptr<TempoApi::Result>>
                run(const TempoApi::StartInput &input) override {
                auto prepared = otter::PreparedSamples::prepare(input.audio, m_schema.sampleRate,
                                                                m_schema.channelCount,
                                                                m_schema.maxSegmentDuration);
                if (!prepared) {
                    return prepared.takeError();
                }
                const auto samples = prepared.take();

                const auto minimum = static_cast<std::size_t>(std::max<long long>(
                    static_cast<long long>(MINIMUM_SECONDS) * m_schema.sampleRate,
                    4LL * m_chunking.reflectPad));
                if (samples.size() < minimum) {
                    return srt::Error(srt::Error::InvalidArgument,
                                      "a tempo analysis needs at least " +
                                          std::to_string(MINIMUM_SECONDS) +
                                          " s of audio; the span is " +
                                          std::to_string(static_cast<double>(samples.size()) /
                                                         m_schema.sampleRate) +
                                          " s");
                }

                // One frame per hop, plus the frame that starts at sample zero.
                const int total = 1 + static_cast<int>(samples.size()) / m_chunking.hop;
                const auto starts = tempo::chunkStarts(total, m_chunking);
                if (starts.empty()) {
                    return srt::Error(AnalysisError::Internal,
                                      "the span yields no chunk to analyze");
                }

                std::vector<std::vector<double>> beatPredictions;
                std::vector<std::vector<double>> downbeatPredictions;
                beatPredictions.reserve(starts.size());
                downbeatPredictions.reserve(starts.size());
                for (std::size_t k = 0; k < starts.size(); ++k) {
                    if (auto stopped = checkCancelled(); !stopped) {
                        return stopped.takeError();
                    }

                    // A chunk is always the full length of the graph's input, read from the audio
                    // by reflecting the samples beyond its ends.
                    const auto chunk =
                        tempo::audioChunk(samples.data(), samples.size(), starts[k], m_chunking);
                    const auto view = otter::PreparedSamples::view(chunk);
                    auto tensor = otter::onnx::waveformTensor(view);
                    if (!tensor) {
                        return tensor.takeError();
                    }
                    otter::onnx::Tensors inputs;
                    inputs[tensors::AUDIO] = tensor.take();

                    auto ran = runModel(*m_session, std::move(inputs),
                                        {tensors::BEATS, tensors::DOWNBEATS}, "beatthis model");
                    if (!ran) {
                        return ran.takeError();
                    }
                    const auto outputs = ran.take();

                    auto keptBeats = readChunkLogits(outputs.at(tensors::BEATS), m_chunking.frames,
                                                     tensors::BEATS);
                    if (!keptBeats) {
                        return keptBeats.takeError();
                    }
                    beatPredictions.push_back(keptBeats.take());
                    auto keptDownbeats = readChunkLogits(outputs.at(tensors::DOWNBEATS),
                                                         m_chunking.frames, tensors::DOWNBEATS);
                    if (!keptDownbeats) {
                        return keptDownbeats.takeError();
                    }
                    downbeatPredictions.push_back(keptDownbeats.take());

                    if (input.progress && !input.progress(static_cast<double>(k + 1) /
                                                          static_cast<double>(starts.size()))) {
                        // The callback answered that the execution does not continue, so the stop
                        // is requested here and the check below reports it.
                        (void) stop();
                    }
                }
                if (auto stopped = checkCancelled(); !stopped) {
                    return stopped.takeError();
                }

                const auto beatCurve = tempo::aggregate(beatPredictions, starts, total, m_chunking);
                const auto downbeatCurve =
                    tempo::aggregate(downbeatPredictions, starts, total, m_chunking);

                const auto estimate = tempo::tempoFromLogits(beatCurve, m_post);
                std::vector<double> downbeatTimes;
                if (!estimate.beats.empty()) {
                    for (const auto peak : tempo::peakFrames(downbeatCurve, m_post)) {
                        downbeatTimes.push_back(peak / m_post.fps);
                    }
                }
                const auto downbeats = tempo::snapToBeats(downbeatTimes, estimate.beats);

                auto result = std::make_unique<TempoApi::Result>();
                result->bpm = estimate.hasBpm ? estimate.bpm : 0;
                result->beats.reserve(estimate.beats.size());
                for (const auto time : estimate.beats) {
                    result->beats.push_back(input.audio.startTime + time);
                }
                result->downbeats.reserve(downbeats.size());
                for (const auto time : downbeats) {
                    result->downbeats.push_back(input.audio.startTime + time);
                }
                return result;
            }

        private:
            ds::InferenceSession *m_session = nullptr;
            const TempoApi::Exports &m_schema;
            tempo::Chunking m_chunking;
            tempo::Post m_post;
        };

    }

    srt::Expected<std::vector<double>> readChunkLogits(const otter::onnx::TensorPtr &tensor,
                                                       int frames, const char *what) {
        if (!tensor) {
            return srt::Error(otter::AnalysisError::ModelFailed, std::string(what) + " is missing");
        }
        if (tensor->dataType() != ds::ITensor::Float) {
            return srt::Error(otter::AnalysisError::ModelMismatch,
                              std::string(what) + " is not a float tensor");
        }
        const auto shape = tensor->shape();
        if (shape.size() != 2 || shape[0] != 1 || shape[1] != frames) {
            return srt::Error(otter::AnalysisError::ModelMismatch,
                              std::string(what) + " is not a [1, " + std::to_string(frames) +
                                  "] tensor");
        }
        const auto view = tensor->view<float>();
        if (frames <= 0 || view.size() != static_cast<std::size_t>(frames)) {
            return srt::Error(otter::AnalysisError::ModelMismatch,
                              std::string(what) + " holds " + std::to_string(view.size()) +
                                  " values, not the " + std::to_string(frames) +
                                  " frames that one chunk covers");
        }
        for (const float value : view) {
            if (!std::isfinite(value)) {
                return srt::Error(otter::AnalysisError::ModelMismatch,
                                  std::string(what) +
                                      " carries a value that is not a finite number");
            }
        }
        return std::vector<double>(view.begin(), view.end());
    }

    srt::Expected<std::unique_ptr<srt::ContribExports>>
        BeatThisInterpreter::createExports(const srt::ContribSpec &spec) const {
        auto read = TempoApi::Exports::read(spec);
        if (!read) {
            return read.takeError();
        }
        auto schema = read.take();
        if (schema->sampleRate != MODEL_SAMPLE_RATE) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the beatthis variant runs at " + std::to_string(MODEL_SAMPLE_RATE) +
                                  " Hz; the exports declare " + std::to_string(schema->sampleRate));
        }
        if (schema->channelCount != 1) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the beatthis variant feeds its model one channel, and the exports "
                              "declare " +
                                  std::to_string(schema->channelCount));
        }
        return std::unique_ptr<srt::ContribExports>(schema.release());
    }

    srt::Expected<std::unique_ptr<srt::ContribConfiguration>>
        BeatThisInterpreter::createConfiguration(const srt::ContribSpec &spec) const {
        const auto &value = spec.manifestConfiguration();
        if (!value.isObject()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the beatthis configuration must be an object");
        }
        const auto object = value.toObject();
        if (auto checked = otter::manifest::rejectUnknownKeys(
                object,
                {"model", "frames", "border", "samples", "hop", "reflectPad", "fps", "maxpoolWidth",
                 "minLogit", "dedupWidth"},
                "the beatthis configuration");
            !checked) {
            return checked.takeError();
        }

        auto result = std::make_unique<BeatThisConfiguration>();
        if (auto read = otter::onnx::readPaths(object, spec.declarationPath().parent_path(),
                                               {
                                                   {"model", &result->model}
        },
                                               {"model"}, "the beatthis configuration");
            !read) {
            return read.takeError();
        }

        // The counts belong to the export. A declaration that states them lets a second export
        // reuse this variant unchanged; one that omits them gets the values of the reference
        // export.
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
        const auto real = [&object](const char *key, double &target) -> srt::Expected<void> {
            const auto it = object.find(key);
            if (it == object.end()) {
                return srt::Expected<void>();
            }
            auto read = otter::manifest::readPositiveDouble(it->second, key);
            if (!read) {
                return read.takeError();
            }
            target = read.take();
            return srt::Expected<void>();
        };

        const std::pair<const char *, int *> counts[] = {
            {"frames",       &result->chunking.frames    },
            {"border",       &result->chunking.border    },
            {"samples",      &result->chunking.samples   },
            {"hop",          &result->chunking.hop       },
            {"reflectPad",   &result->chunking.reflectPad},
            {"maxpoolWidth", &result->post.maxpoolWidth  },
            {"dedupWidth",   &result->post.dedupWidth    },
        };
        for (const auto &[key, target] : counts) {
            if (auto read = number(key, *target); !read) {
                return read.takeError();
            }
        }
        if (auto read = real("fps", result->post.fps); !read) {
            return read.takeError();
        }
        // The threshold is the one value that may legitimately be negative or zero, so it is read
        // as a plain number rather than as a positive one.
        if (const auto it = object.find("minLogit"); it != object.end()) {
            if (!it->second.isNumber()) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the beatthis configuration needs a number for minLogit");
            }
            const auto minLogit = it->second.toDouble();
            // An overflowing exponent parses as an infinity, which is not a threshold a finite
            // logit can be compared with.
            if (!std::isfinite(minLogit)) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "the beatthis configuration needs a finite number for minLogit");
            }
            result->post.minLogit = minLogit;
        }

        const auto &chunking = result->chunking;
        const auto &post = result->post;
        const std::pair<const char *, int> positiveCounts[] = {
            {"frames",       chunking.frames    },
            {"border",       chunking.border    },
            {"samples",      chunking.samples   },
            {"hop",          chunking.hop       },
            {"reflectPad",   chunking.reflectPad},
            {"maxpoolWidth", post.maxpoolWidth  },
            {"dedupWidth",   post.dedupWidth    },
        };
        for (const auto &[key, value] : positiveCounts) {
            if (value <= 0) {
                return srt::Error(srt::Error::InvalidFormat,
                                  std::string("the beatthis configuration needs a positive ") +
                                      key);
            }
        }
        if (post.maxpoolWidth % 2 == 0) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the beatthis configuration needs an odd maxpoolWidth");
        }
        // The chunk stride is frames minus twice the border. Computing the comparison in a wider
        // type rejects any pair whose stride would not fit, and also rejects a border so large
        // that doubling it overflows int.
        if (static_cast<long long>(chunking.frames) <= 2LL * chunking.border) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the beatthis configuration needs frames greater than twice "
                              "border");
        }
        // The run multiplies reflectPad by four to find the reflected span, so the value must
        // leave room for that product in int.
        if (chunking.reflectPad > std::numeric_limits<int>::max() / 4) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the beatthis configuration needs reflectPad at most " +
                                  std::to_string(std::numeric_limits<int>::max() / 4));
        }
        if (!std::isfinite(post.fps) || !(post.fps > 0)) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the beatthis configuration needs a finite fps greater than zero");
        }

        return std::unique_ptr<srt::ContribConfiguration>(result.release());
    }

    srt::Expected<std::unique_ptr<srt::InferenceExecutive>>
        BeatThisInterpreter::createInference(srt::InferenceSpec &spec,
                                             const srt::ContribImportOptions &,
                                             const srt::InferenceRuntimeOptions &) {
        const auto configuration =
            spec.configuration() ? spec.configuration()->as<BeatThisConfiguration>() : nullptr;
        const auto schema = spec.exports() ? spec.exports()->as<TempoApi::Exports>() : nullptr;
        if (configuration == nullptr || schema == nullptr) {
            return srt::Error(AnalysisError::Internal,
                              "this declaration carries no beatthis configuration");
        }
        auto session = otter::onnx::openSession(spec, configuration->model, "beatthis model");
        if (!session) {
            return session.takeError();
        }
        return std::unique_ptr<srt::InferenceExecutive>(new BeatThisExecutive(
            spec, session.take(), *schema, configuration->chunking, configuration->post));
    }

}
