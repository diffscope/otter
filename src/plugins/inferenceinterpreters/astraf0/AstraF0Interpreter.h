#ifndef OTTER_INFERENCEINTERPRETERS_ASTRAF0_ASTRAF0INTERPRETER_H
#define OTTER_INFERENCEINTERPRETERS_ASTRAF0_ASTRAF0INTERPRETER_H

#include <memory>

#include <otter/Analysis/Provider/AnalysisInterpreter.h>
#include <otter/Api/F0/1/F0ApiL1.h>

namespace otter::astraf0 {

    /// The variant this provider implements.
    inline const srt::ContribContractTriplet Triplet{Api::F0::L1::Contract, "astraf0"};

    /// Reads the declaration and creates analyzers.
    class AstraF0Interpreter : public otter::AnalysisInterpreter {
    public:
        AstraF0Interpreter() = default;
        srt::Expected<std::unique_ptr<srt::ContribExports>>
            createExports(const srt::ContribSpec &spec) const override;
        srt::Expected<std::unique_ptr<srt::ContribConfiguration>>
            createConfiguration(const srt::ContribSpec &spec) const override;
        srt::Expected<std::unique_ptr<srt::InferenceExecutive>>
            createInference(srt::InferenceSpec &spec, const srt::ContribImportOptions &,
                            const srt::InferenceRuntimeOptions &) override;
    };

}

#endif // OTTER_INFERENCEINTERPRETERS_ASTRAF0_ASTRAF0INTERPRETER_H
