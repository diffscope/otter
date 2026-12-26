#include "AstraF0Interpreter.h"

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <synthrt/Support/Expected.h>
#include <synthrt/Support/Json.h>

#include <dsinfer/Core/Tensor.h>
#include <dsinfer/Inference/InferenceSession.h>

#include <otter/Analysis/AnalysisError.h>
#include <otter/Analysis/Provider/AnalysisInput.h>
#include <otter/Analysis/Provider/AnalysisInterpreter.h>
#include <otter/Api/F0/1/F0ApiL1.h>
#include <analysisutil/F0Curve.h>
#include <analysisutil/ManifestValues.h>

#include <onnxutil/OnnxSupport.h>

namespace F0Api = otter::Api::F0::L1;

namespace otter::astraf0 {

    namespace {

        // The sample rate and frame interval are properties of the exported front end. A frame
        // covers 160 samples at 16000 Hz, including the final boundary frame.
        constexpr int MODEL_SAMPLE_RATE = 16000;
        constexpr int MODEL_HOP = 160;
        constexpr double MODEL_INTERVAL = 0.01;
        constexpr std::size_t MODEL_MINIMUM_SAMPLES = 513;

        // The exported graph uses the upstream single-pass path. Its 1600-frame chunk limit is
        // slightly above this duration, so host slicing keeps every execution within one chunk.
        constexpr double MODEL_MAX_SEGMENT_DURATION = 15.0;

        // The model's own defaults when a declaration does not include the corresponding knob.
        constexpr double FALLBACK_VOICING_THRESHOLD = 0.06;
        constexpr bool FALLBACK_INTERPOLATE = false;

        // Tensor names shared with scripts/export-astraf0-onnx.py.
        namespace tensors {

            constexpr char WAVEFORM[] = "waveform";
            constexpr char THRESHOLD[] = "threshold";
            constexpr char F0[] = "f0";
            constexpr char VOICED[] = "voiced";

        }

        // The variant configuration contains only the path to the exported graph.
        class AstraF0Configuration : public srt::ContribConfiguration {
        public:
            AstraF0Configuration() : srt::ContribConfiguration(Triplet) {
            }

            std::filesystem::path model;
        };

        class AstraF0Executive : public otter::onnx::OnnxExecutive<F0Api::Executive> {
        public:
            AstraF0Executive(srt::InferenceSpec &spec,
                             std::unique_ptr<ds::InferenceSession> session,
                             const F0Api::Exports &schema)
                : OnnxExecutive(spec), m_session(own(std::move(session))), m_schema(schema) {
            }

            ~AstraF0Executive() override {
                (void) quit();
                (void) wait();
                closeSessions();
            }

        protected:
            srt::Expected<std::unique_ptr<F0Api::Result>>
                run(const F0Api::StartInput &input) override {
                const auto &audio = input.audio;
                auto prepared = otter::PreparedSamples::prepare(
                    audio, m_schema.sampleRate, m_schema.channelCount, m_schema.maxSegmentDuration);
                if (!prepared) {
                    return prepared.takeError();
                }
                auto waveform = prepared.take();
                const auto sampleCount = waveform.size();
                const auto retainedFrames = sampleCount / MODEL_HOP + 1;
                PreparedSamples modelInput = waveform;
                if (sampleCount < MODEL_MINIMUM_SAMPLES) {
                    // Upstream pads spans of at most 512 samples to 513 with zeros before STFT.
                    // The graph is exported without a dynamic Python branch, so reproduce it here.
                    std::vector<float> padded(waveform.begin(), waveform.end());
                    padded.resize(MODEL_MINIMUM_SAMPLES, 0.0f);
                    modelInput = PreparedSamples::own(std::move(padded));
                }
                const auto graphFrames = modelInput.size() / MODEL_HOP + 1;

                auto voicing = m_schema.voicingThreshold.choose(
                    input.voicingThreshold, FALLBACK_VOICING_THRESHOLD, "voicingThreshold");
                if (!voicing) {
                    return voicing.takeError();
                }
                const auto threshold = static_cast<float>(voicing.take());

                if (input.progress && !input.progress(0)) {
                    (void) stop();
                }
                if (auto stopped = checkCancelled(); !stopped) {
                    return stopped.takeError();
                }

                otter::onnx::Tensors inputs;
                {
                    auto tensor = otter::onnx::waveformTensor(modelInput);
                    if (!tensor) {
                        return tensor.takeError();
                    }
                    inputs[tensors::WAVEFORM] = tensor.take();
                }
                {
                    auto tensor = ds::Tensor::createScalar<float>(threshold, true);
                    if (!tensor) {
                        return tensor.takeError();
                    }
                    inputs[tensors::THRESHOLD] = tensor.take();
                }
                auto ran = runModel(*m_session, std::move(inputs), {tensors::F0, tensors::VOICED},
                                    "astraf0 model");
                if (!ran) {
                    return ran.takeError();
                }
                const auto outputs = ran.take();

                auto result = std::make_unique<F0Api::Result>();
                result->startTime = audio.startTime;
                result->interval = m_schema.interval;

                auto f0 = otter::onnx::readFloats(outputs.at(tensors::F0), tensors::F0);
                if (!f0) {
                    return f0.takeError();
                }
                result->f0 = f0.take();
                if (result->f0.size() != graphFrames) {
                    return srt::Error(otter::AnalysisError::ModelMismatch,
                                      "the astraf0 model returned " +
                                          std::to_string(result->f0.size()) + " frequencies for " +
                                          std::to_string(graphFrames) + " frames");
                }
                for (const auto value : result->f0) {
                    if (!std::isfinite(value) || value < 0.0f) {
                        return srt::Error(otter::AnalysisError::ModelMismatch,
                                          "the astraf0 model returned a negative or non-finite "
                                          "frequency");
                    }
                }

                const auto &voiced = outputs.at(tensors::VOICED);
                if (voiced->dataType() != ds::ITensor::Bool) {
                    return srt::Error(otter::AnalysisError::ModelMismatch, "voiced is not boolean");
                }
                const auto voicedRaw = voiced->rawView();
                if (voicedRaw.size() != result->f0.size()) {
                    return srt::Error(otter::AnalysisError::ModelMismatch,
                                      "the astraf0 model returned " +
                                          std::to_string(voicedRaw.size()) + " voicing flags for " +
                                          std::to_string(result->f0.size()) + " frames");
                }
                result->voiced.resize(voicedRaw.size());
                for (std::size_t i = 0; i < voicedRaw.size(); ++i) {
                    const bool isVoiced = voicedRaw[i] != std::byte{0};
                    if (isVoiced && result->f0[i] <= 0.0f) {
                        return srt::Error(otter::AnalysisError::ModelMismatch,
                                          "the astraf0 model marked a frame voiced without a "
                                          "positive frequency");
                    }
                    result->voiced[i] = isVoiced ? 1 : 0;
                }

                // A padded short input yields frames beyond its logical duration. For every span,
                // the upstream front end also emits a frame at t = duration when duration is an
                // exact multiple of the hop. A host span is half-open, so retain only its grid
                // and drop that boundary duplicate. The next span supplies its own first frame.
                result->f0.resize(retainedFrames);
                result->voiced.resize(retainedFrames);
                if (sampleCount % MODEL_HOP == 0) {
                    result->f0.pop_back();
                    result->voiced.pop_back();
                }

                // The exported graph already zeroes unvoiced frequencies. The knob is an optional
                // host-side post-process and never changes the measurement flags.
                if (m_schema.interpolateUnvoiced.choose(input.interpolateUnvoiced,
                                                        FALLBACK_INTERPOLATE)) {
                    otter::support::interpolateUnvoiced(result->f0, result->voiced);
                } else {
                    for (std::size_t i = 0; i < result->f0.size(); ++i) {
                        if (!result->voiced[i]) {
                            result->f0[i] = 0;
                        }
                    }
                }

                if (input.progress && !input.progress(1)) {
                    (void) stop();
                }
                return result;
            }

            ds::InferenceSession *m_session;

            // Owned by the spec, which outlives every executive created from it.
            const F0Api::Exports &m_schema;
        };

    }

    srt::Expected<std::unique_ptr<srt::ContribExports>>
        AstraF0Interpreter::createExports(const srt::ContribSpec &spec) const {
        auto schema = F0Api::Exports::read(spec);
        if (!schema) {
            return schema.takeError();
        }
        const auto &declared = **schema;
        if (declared.sampleRate != MODEL_SAMPLE_RATE) {
            return srt::Error(srt::Error::InvalidFormat, "the astraf0 variant runs at " +
                                                             std::to_string(MODEL_SAMPLE_RATE) +
                                                             " Hz; the exports declare " +
                                                             std::to_string(declared.sampleRate));
        }
        if (declared.interval != MODEL_INTERVAL) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the astraf0 variant produces a frame every " +
                                  std::to_string(MODEL_INTERVAL) + " s; the exports declare " +
                                  std::to_string(declared.interval));
        }
        if (declared.channelCount != 1) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the astraf0 variant feeds its model one channel, and the exports "
                              "declare " +
                                  std::to_string(declared.channelCount));
        }
        if (declared.maxSegmentDuration <= 0.0 ||
            declared.maxSegmentDuration > MODEL_MAX_SEGMENT_DURATION) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the astraf0 variant runs one graph pass for at most " +
                                  std::to_string(MODEL_MAX_SEGMENT_DURATION) +
                                  " s per segment; the exports declare " +
                                  std::to_string(declared.maxSegmentDuration));
        }
        return std::unique_ptr<srt::ContribExports>(schema.take().release());
    }

    srt::Expected<std::unique_ptr<srt::ContribConfiguration>>
        AstraF0Interpreter::createConfiguration(const srt::ContribSpec &spec) const {
        const auto &value = spec.manifestConfiguration();
        if (!value.isObject()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the astraf0 configuration must be an object");
        }
        const auto object = value.toObject();
        if (auto checked =
                otter::manifest::rejectUnknownKeys(object, {"model"}, "the astraf0 configuration");
            !checked) {
            return checked.takeError();
        }
        auto result = std::make_unique<AstraF0Configuration>();
        if (auto read = otter::onnx::readPaths(object, spec.declarationPath().parent_path(),
                                               {
                                                   {"model", &result->model},
        },
                                               {"model"}, "the astraf0 configuration");
            !read) {
            return read.takeError();
        }
        return std::unique_ptr<srt::ContribConfiguration>(result.release());
    }

    srt::Expected<std::unique_ptr<srt::InferenceExecutive>>
        AstraF0Interpreter::createInference(srt::InferenceSpec &spec,
                                            const srt::ContribImportOptions &,
                                            const srt::InferenceRuntimeOptions &) {
        const auto configuration =
            spec.configuration() ? spec.configuration()->as<AstraF0Configuration>() : nullptr;
        const auto schema = spec.exports() ? spec.exports()->as<F0Api::Exports>() : nullptr;
        if (configuration == nullptr || schema == nullptr) {
            return srt::Error(otter::AnalysisError::Internal,
                              "this declaration carries no astraf0 configuration");
        }
        // The network is small and its mel front end runs efficiently on the CPU. Keeping the
        // graph on CPU also avoids accelerator partitioning around its DFT and normalization ops.
        auto session = otter::onnx::openSession(spec, configuration->model, "astraf0 model", true);
        if (!session) {
            return session.takeError();
        }
        return std::unique_ptr<srt::InferenceExecutive>(
            new AstraF0Executive(spec, session.take(), *schema));
    }

}
