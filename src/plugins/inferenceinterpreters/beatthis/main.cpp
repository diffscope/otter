#include <memory>
#include <string_view>

#include <stdcorelib/plugin/plugin.h>

#include <synthrt/SVS/InferenceInterpreterPlugin.h>

#include <otter/Api/Tempo/1/TempoApiL1.h>

#include "BeatThisInterpreter.h"
#include <onnxutil/OnnxSupport.h>

namespace TempoApi = otter::Api::Tempo::L1;

namespace otter::beatthis {

    class BeatThisPlugin : public srt::InferenceInterpreterPlugin {
    public:
        srt::Expected<std::unique_ptr<srt::ContribInterpreter>>
            create(const srt::ContribContractTriplet &triplet) override {
            if (auto served = otter::onnx::checkServed(triplet, Triplet); !served) {
                return served.takeError();
            }
            return std::unique_ptr<srt::ContribInterpreter>(new BeatThisInterpreter());
        }
    };

}

STDC_EXPORT_PLUGIN(otter::beatthis::BeatThisPlugin)
