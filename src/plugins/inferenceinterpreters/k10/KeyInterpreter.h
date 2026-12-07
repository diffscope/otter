#ifndef OTTER_INFERENCEINTERPRETERS_K10_KEYINTERPRETER_H
#define OTTER_INFERENCEINTERPRETERS_K10_KEYINTERPRETER_H

#include <memory>

#include <otter/Analysis/Provider/AnalysisInterpreter.h>
#include <otter/Api/Key/1/KeyApiL1.h>

namespace otter::k10 {

    /// The variant this provider implements.
    inline const srt::ContribContractTriplet Triplet{Api::Key::L1::Contract, "k10"};

    /// Reads the declaration and creates analyzers.
    class KeyInterpreter : public otter::AnalysisInterpreter {
    public:
        KeyInterpreter() = default;
        srt::Expected<std::unique_ptr<srt::ContribExports>>
            createExports(const srt::ContribSpec &spec) const override;
        srt::Expected<std::unique_ptr<srt::ContribConfiguration>>
            createConfiguration(const srt::ContribSpec &spec) const override;
        srt::Expected<std::unique_ptr<srt::InferenceExecutive>>
            createInference(srt::InferenceSpec &spec, const srt::ContribImportOptions &,
                            const srt::InferenceRuntimeOptions &) override;
    };

}

#endif // OTTER_INFERENCEINTERPRETERS_K10_KEYINTERPRETER_H
