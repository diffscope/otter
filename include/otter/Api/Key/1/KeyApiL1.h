#ifndef OTTER_API_KEY_1_KEYAPIL1_H
#define OTTER_API_KEY_1_KEYAPIL1_H

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <synthrt/Core/ContribSpec.h>
#include <synthrt/Support/Expected.h>
#include <synthrt/Task/ITask.h>

#include <otter/Analysis/AnalysisError.h>
#include <otter/Analysis/AnalysisExecutive.h>
#include <otter/Analysis/Provider/AnalysisTask.h>
#include <otter/Api/Common/1/CommonApiL1.h>
#include <otter/otter_global.h>

namespace otter::Api::Key::L1 {

    /// Identifies the Key interface contract.
    inline const srt::ContribContract Contract{"org.openvpi.otter.inference.Key", 1};

    /// Whether a key is major or minor.
    enum class Mode {
        Major,
        Minor,
    };

    /// Describes one key and how strongly the analysis supports it.
    struct Candidate {
        /// Pitch class of the tonic, as one of "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#",
        /// "A", "A#", "B". Sharps are the only spelling, so that two candidates for the same key
        /// compare equal.
        std::string tonic;

        /// Whether the key is major or minor.
        Mode mode = Mode::Major;

        /// Confidence in the inclusive range from 0 to 1.
        ///
        /// The value is comparable within one result and not across variants: a variant that reads
        /// a soft maximum reports a probability, and a variant that scores templates reports a
        /// correlation. A host displays it and does not threshold it.
        double confidence = 0;
    };

    /// Describes the capabilities exported by a key analysis contribution.
    ///
    /// This is the contract's \c exports block, read by the host before it prepares any audio.
    /// Its syntax belongs to the interface and level, not to a variant, so every variant of this
    /// contract declares the same keys and a host reads them the same way. The machine readable
    /// schema is docs/schemas/key-1-exports.schema.json.
    class Exports : public srt::ContribExports {
    public:
        inline Exports() : srt::ContribExports(Contract) {
        }

        /// Input sample rate in hertz. The host resamples its audio to this rate.
        int sampleRate = 0;

        /// Input channel count.
        int channelCount = 1;

        /// Longest span this analyzer accepts in one execution, in seconds. The declaration states
        /// no limit by omitting the field, which leaves this member at 0. Explicit 0 is rejected.
        ///
        /// The limit is a hard constraint rather than a recommendation: the host slices the audio,
        /// because a model that cannot encode more than a minute of audio fails instead of
        /// degrading.
        double maxSegmentDuration = 0;

        /// How many alternates a result carries beyond the best key.
        int alternatives = 3;

        /// Reads the \c exports block of \a spec as a Key Level 1 schema.
        ///
        /// Every provider of this contract reads its declaration through this function, so two
        /// variants cannot differ in the interpretation of a key or in the reporting of an invalid
        /// value. A variant then checks the result against the capabilities of its own models.
        ///
        /// \c sampleRate is required. \c channelCount defaults to 1, \c maxSegmentDuration to no
        /// limit, and \c alternatives to three.
        ///
        /// \return The schema, or an \c InvalidFormat error that describes the first invalid value.
        OTTER_EXPORT static srt::Expected<std::unique_ptr<Exports>>
            read(const srt::ContribSpec &spec);
    };

    /// Returns the spelling of \a mode that a declaration and a result use.
    OTTER_EXPORT const char *toString(Mode mode) noexcept;

    /// Contains the import options of a key analysis module, which identify only the contract.
    ///
    /// A host creating an analyzer at top level passes these to
    /// \c srt::InferenceSpec::createInference together with the runtime options.
    class ImportOptions : public otter::AnalysisImportOptions {
    public:
        inline ImportOptions() : otter::AnalysisImportOptions(Contract) {
        }
    };

    /// Contains runtime options used when creating a key analyzer.
    class RuntimeOptions : public otter::AnalysisRuntimeOptions {
    public:
        inline RuntimeOptions() : otter::AnalysisRuntimeOptions(Contract) {
        }
    };

    /// Supplies audio for one key analysis execution.
    class StartInput : public srt::TaskStartInput {
    public:
        /// Payload type and version of this class. The task interface compares the type() and
        /// version() of an untyped input with these values before it converts the input to this
        /// class.
        inline static const auto &Contract = L1::Contract;

        inline StartInput() : srt::TaskStartInput(Contract) {
        }

        /// Audio to analyze.
        Common::L1::AudioSegment audio;

        /// Receives progress in the inclusive range from 0 to 1.
        Common::L1::ProgressCallback progress;
    };

    /// Contains the key of one span.
    class Result : public srt::TaskResult {
    public:
        /// Payload type and version of this class. The task interface compares the type() and
        /// version() of an untyped result with these values before it converts the result to
        /// this class.
        inline static const auto &Contract = L1::Contract;

        inline Result() : srt::TaskResult(Contract) {
        }

        /// The key that the analysis supports most.
        ///
        /// Every field is empty or zero when the span carries no key, which happens for silence:
        /// a host checks \c tonic rather than guessing from the confidence.
        Candidate key;

        /// The other keys that the analysis supports, in descending order of confidence.
        ///
        /// The list holds at most \c Exports::alternatives entries and never repeats the key of
        /// \c key. It is empty when the span carries no key.
        std::vector<Candidate> alternatives;
    };

    /// Executes one key analysis model using Level 1 typed payloads.
    class Executive : public otter::AnalysisExecutive {
    public:
        using AsyncCallback = std::function<void(srt::Expected<std::unique_ptr<Result>> result)>;

        /// Executes one key analysis synchronously.
        ///
        /// Only one execution runs at a time, and a call during another execution is rejected. A
        /// stop request that arrives during the execution causes an error, and state() then
        /// returns \c Canceled.
        ///
        /// \return The result of the execution, or the error that the execution reports. The
        /// error code is \c AnalysisError::Cancelled if the execution detected a stop request.
        srt::Expected<std::unique_ptr<Result>> start(const StartInput &input) {
            return m_task.run(input);
        }

        /// Starts one asynchronous key analysis on a worker thread.
        ///
        /// The callback may start the next execution or destroy this executive.
        ///
        /// \return An empty value if the execution started, or the error that prevented the
        /// start.
        srt::Expected<void> startAsync(std::shared_ptr<const StartInput> input,
                                       AsyncCallback callback) {
            return m_task.runAsync(std::move(input), std::move(callback));
        }

        /// Returns the state of the current or most recently completed execution.
        srt::ITask::State state() const noexcept override {
            return m_task.state();
        }

        /// Creates the analyzer of a loaded Key module.
        ///
        /// A host creates an analyzer through this function without importing the module first. The
        /// options identify only the interface contract and its level.
        ///
        /// The type of the executive is checked rather than assumed, because a third-party variant
        /// may supply the interpreter. An executive of another contract is rejected with
        /// \c AnalysisError::ContractViolation instead of being converted.
        ///
        /// \return The analyzer, the error of \c srt::InferenceSpec::createInference, or an
        /// \c AnalysisError::ContractViolation error if the executive is not an Executive.
        static srt::Expected<std::unique_ptr<Executive>> create(srt::InferenceSpec &spec) {
            auto made = spec.createInference(ImportOptions(), RuntimeOptions());
            if (!made) {
                return made.takeError();
            }
            auto executive = made.take();
            auto typed = dynamic_cast<Executive *>(executive.get());
            if (typed == nullptr) {
                return srt::Error(AnalysisError::ContractViolation,
                                  "the interpreter of " + spec.triplet().variant() +
                                      " created an executive that is not an Executive");
            }
            (void) executive.release();
            return std::unique_ptr<Executive>(typed);
        }

    protected:
        /// Requests cancellation of the current execution. A provider whose model session blocks
        /// overrides this function, calls it, and then also cancels the session.
        srt::Expected<void> quit() override {
            return m_task.stop();
        }

        /// Waits for the current execution and, for an asynchronous execution, its callback. A
        /// provider with model sessions overrides this function, calls it, and then also waits
        /// for the sessions.
        srt::Expected<void> wait() override {
            return m_task.waitForFinished();
        }

        /// Runs the body of one execution. It is the only function that a provider implements.
        ///
        /// The function runs on the caller's thread for start() and on a worker thread for
        /// startAsync(). It polls cancelled() at the granularity at which it can stop, and returns
        /// cancelledError() if a stop was requested. The provider's destructor must call stop()
        /// and waitForFinished() before it destroys any object that the body reads.
        virtual srt::Expected<std::unique_ptr<Result>> run(const StartInput &input) = 0;

        /// Returns whether a stop has been requested for the current execution.
        bool cancelled() const noexcept {
            return m_task.cancelled();
        }

        explicit Executive(srt::InferenceSpec &spec)
            : otter::AnalysisExecutive(spec),
              m_task([this](const StartInput &input) { return run(input); }) {
        }

    private:
        // Declared last because the body captures this object.
        otter::AnalysisTask<StartInput, Result> m_task;
    };

}

#endif // OTTER_API_KEY_1_KEYAPIL1_H
