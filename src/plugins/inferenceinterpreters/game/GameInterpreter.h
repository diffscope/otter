#ifndef OTTER_INFERENCEINTERPRETERS_GAME_GAMEINTERPRETER_H
#define OTTER_INFERENCEINTERPRETERS_GAME_GAMEINTERPRETER_H

#include <memory>
#include <vector>

#include <otter/Analysis/Provider/AnalysisInterpreter.h>
#include <otter/Api/Note/1/NoteApiL1.h>

namespace otter::game {

    inline const srt::ContribContractTriplet Triplet{Api::Note::L1::Contract, "game"};

    class GameInterpreter : public otter::AnalysisInterpreter {
    public:
        GameInterpreter() = default;
        srt::Expected<std::unique_ptr<srt::ContribExports>>
            createExports(const srt::ContribSpec &spec) const override;
        srt::Expected<std::unique_ptr<srt::ContribConfiguration>>
            createConfiguration(const srt::ContribSpec &spec) const override;
        srt::Expected<std::unique_ptr<srt::InferenceExecutive>>
            createInference(srt::InferenceSpec &spec, const srt::ContribImportOptions &,
                            const srt::InferenceRuntimeOptions &) override;
    };

    /// Lays out one estimator output on the host's timeline.
    ///
    /// \param durations note durations in seconds, one per note
    /// \param keys MIDI note numbers reported by the estimator, one per duration
    /// \param confidences note confidences in the inclusive range from 0 to 1, one per duration
    /// \param startTime start of the analyzed span on the host's timeline
    /// \param cutoff confidence below which a note is dropped from the result
    /// \return The notes, or \c AnalysisError::ModelMismatch if the arrays disagree in length, a
    ///         value is not finite, a duration is negative, a key lies outside the MIDI range from
    ///         0 to 127 or a confidence lies outside the inclusive range from 0 to 1.
    srt::Expected<std::unique_ptr<Api::Note::L1::Result>>
        layOutNotes(const std::vector<float> &durations, const std::vector<float> &keys,
                    const std::vector<float> &confidences, double startTime, double cutoff);

}

#endif // OTTER_INFERENCEINTERPRETERS_GAME_GAMEINTERPRETER_H
