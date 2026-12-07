#include <memory>
#include <string_view>

#include <stdcorelib/plugin/plugin.h>

#include <synthrt/SVS/InferenceInterpreterPlugin.h>

#include <otter/Api/Key/1/KeyApiL1.h>

#include "KeyInterpreter.h"
#include <onnxutil/OnnxSupport.h>

namespace KeyApi = otter::Api::Key::L1;

namespace otter::k10 {

    class K10Plugin : public srt::InferenceInterpreterPlugin {
    public:
        srt::Expected<std::unique_ptr<srt::ContribInterpreter>>
            create(const srt::ContribContractTriplet &triplet) override {
            if (auto served = otter::onnx::checkServed(triplet, Triplet); !served) {
                return served.takeError();
            }
            return std::unique_ptr<srt::ContribInterpreter>(new KeyInterpreter());
        }
    };

}

STDC_EXPORT_PLUGIN(otter::k10::K10Plugin)
