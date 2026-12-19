#include "KnownNotes.h"

#include <cmath>

namespace otter::support {

    srt::Expected<void> checkKnownNotes(const std::vector<Api::Note::L1::KnownNote> &notes,
                                        const Api::Common::L1::AudioSegment &audio) {
        if (!std::isfinite(audio.startTime)) {
            return srt::Error(srt::Error::InvalidArgument, "the audio start time is not finite");
        }
        const double audioDuration = audio.duration();
        if (!std::isfinite(audioDuration) || audioDuration < 0) {
            return srt::Error(srt::Error::InvalidArgument,
                              "the audio duration is not finite or is negative");
        }

        const double spanEnd = audio.startTime + audioDuration;
        if (!std::isfinite(spanEnd)) {
            return srt::Error(srt::Error::InvalidArgument,
                              "the audio span does not end at a finite time");
        }

        // A NaN compares false against every bound, so a non-finite note time would pass every
        // range test below instead of being rejected.
        double previousEnd = audio.startTime;
        for (const auto &note : notes) {
            if (!std::isfinite(note.start)) {
                return srt::Error(srt::Error::InvalidArgument,
                                  "a known note has a non-finite start");
            }
            if (!std::isfinite(note.duration)) {
                return srt::Error(srt::Error::InvalidArgument,
                                  "a known note has a non-finite duration");
            }
            if (note.duration <= 0) {
                return srt::Error(srt::Error::InvalidArgument, "a known note has no duration");
            }
            if (note.start < audio.startTime - TIME_EPSILON) {
                return srt::Error(srt::Error::InvalidArgument,
                                  "a known note starts before the audio does");
            }
            if (note.start < previousEnd - TIME_EPSILON) {
                return srt::Error(srt::Error::InvalidArgument,
                                  "the known notes overlap or are out of order");
            }
            previousEnd = note.start + note.duration;
            if (previousEnd > spanEnd + TIME_EPSILON) {
                return srt::Error(srt::Error::InvalidArgument,
                                  "a known note ends after the audio does");
            }
        }
        return srt::Expected<void>();
    }

}
