#ifndef OTTER_INFERENCEINTERPRETERS_BEATTHIS_BEATTHISINTERPRETER_H
#define OTTER_INFERENCEINTERPRETERS_BEATTHIS_BEATTHISINTERPRETER_H

#include <memory>

#include <otter/Analysis/Provider/AnalysisInterpreter.h>
#include <otter/Api/Tempo/1/TempoApiL1.h>

namespace otter::beatthis {

    /// The variant this provider implements.
    inline const srt::ContribContractTriplet Triplet{Api::Tempo::L1::Contract, "beatthis"};

    /// Reads the declaration and creates analyzers.
    class BeatThisInterpreter : public otter::AnalysisInterpreter {
    public:
        BeatThisInterpreter() = default;
        srt::Expected<std::unique_ptr<srt::ContribExports>>
            createExports(const srt::ContribSpec &spec) const override;
        srt::Expected<std::unique_ptr<srt::ContribConfiguration>>
            createConfiguration(const srt::ContribSpec &spec) const override;
        srt::Expected<std::unique_ptr<srt::InferenceExecutive>>
            createInference(srt::InferenceSpec &spec, const srt::ContribImportOptions &,
                            const srt::InferenceRuntimeOptions &) override;
    };

}

#endif // OTTER_INFERENCEINTERPRETERS_BEATTHIS_BEATTHISINTERPRETER_H
