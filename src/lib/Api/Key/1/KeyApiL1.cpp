#include <otter/Api/Key/1/KeyApiL1.h>

#include <string>
#include <utility>

#include <synthrt/Support/Json.h>

#include <analysisutil/ManifestValues.h>

namespace otter::Api::Key::L1 {

    srt::Expected<std::unique_ptr<Exports>> Exports::read(const srt::ContribSpec &spec) {
        const auto &value = spec.manifestExports();
        if (!value.isObject()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "a Key declaration needs an exports object that specifies the "
                              "accepted audio format");
        }
        const auto object = value.toObject();
        if (auto checked = manifest::rejectUnknownKeys(
                object, {"sampleRate", "channelCount", "maxSegmentDuration", "alternatives"},
                "the Key exports");
            !checked) {
            return checked.takeError();
        }

        auto result = std::make_unique<Exports>();

        const auto rate = object.find("sampleRate");
        if (rate == object.end()) {
            return srt::Error(srt::Error::InvalidFormat, "the Key exports need a sampleRate");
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
        if (const auto it = object.find("alternatives"); it != object.end()) {
            auto number = manifest::readPositiveInt(it->second, "alternatives");
            if (!number) {
                return number.takeError();
            }
            result->alternatives = number.take();
        }
        return result;
    }

    const char *toString(Mode mode) noexcept {
        return mode == Mode::Minor ? "minor" : "major";
    }

}
