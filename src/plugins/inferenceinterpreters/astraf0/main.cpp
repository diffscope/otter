#include <memory>
#include <string_view>

#include <stdcorelib/plugin/plugin.h>

#include <synthrt/SVS/InferenceInterpreterPlugin.h>

#include <otter/Api/F0/1/F0ApiL1.h>

#include "AstraF0Interpreter.h"
#include <onnxutil/OnnxSupport.h>

namespace otter::astraf0 {

    class AstraF0Plugin : public srt::InferenceInterpreterPlugin {
    public:
        srt::Expected<std::unique_ptr<srt::ContribInterpreter>>
            create(const srt::ContribContractTriplet &triplet) override {
            if (auto served = otter::onnx::checkServed(triplet, Triplet); !served) {
                return served.takeError();
            }
            return std::unique_ptr<srt::ContribInterpreter>(new AstraF0Interpreter());
        }
    };

}

STDC_EXPORT_PLUGIN(otter::astraf0::AstraF0Plugin)
