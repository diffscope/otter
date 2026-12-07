#include <otter/Api/Tempo/1/TempoApiL1.h>

#include <string>
#include <utility>

#include <synthrt/Support/Json.h>

#include <analysisutil/ManifestValues.h>

namespace otter::Api::Tempo::L1 {

    srt::Expected<std::unique_ptr<Exports>> Exports::read(const srt::ContribSpec &spec) {
        const auto &value = spec.manifestExports();
        if (!value.isObject()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "a Tempo declaration needs an exports object that specifies the "
                              "accepted audio format");
        }
        const auto object = value.toObject();
        if (auto checked = manifest::rejectUnknownKeys(
                object, {"sampleRate", "channelCount", "maxSegmentDuration"}, "the Tempo exports");
            !checked) {
            return checked.takeError();
        }

        auto result = std::make_unique<Exports>();

        const auto rate = object.find("sampleRate");
        if (rate == object.end()) {
            return srt::Error(srt::Error::InvalidFormat, "the Tempo exports need a sampleRate");
        }
        if (auto number = manifest::readPositiveInt(rate->second, "sampleRate"); number) {
            result->sampleRate = number.take();
        } else {
            return number.takeError();
        }

        if (const auto it = object.find("channelCount"); it != object.end()) {
            auto number = manifest::readPositiveInt(it->second, "channelCount");
            if (!number) {
                return number.takeError();
            }
            result->channelCount = number.take();
        }
        if (const auto it = object.find("maxSegmentDuration"); it != object.end()) {
            auto number = manifest::readPositiveDouble(it->second, "maxSegmentDuration");
            if (!number) {
                return number.takeError();
            }
            result->maxSegmentDuration = number.take();
        }
        return result;
    }

}
