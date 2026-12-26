#include <analysisutil/TempoPost.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>

namespace otter::tempo {

    namespace {

        // A frame that no chunk covers keeps a value below every threshold, so that it can never
        // become a peak.
        constexpr double SENTINEL = -1000.0;

        double median(std::vector<double> values) {
            if (values.empty()) {
                return 0.0;
            }
            const auto middle = values.begin() + static_cast<std::ptrdiff_t>(values.size() / 2);
            std::nth_element(values.begin(), middle, values.end());
            double result = *middle;
            if (values.size() % 2 == 0 && middle != values.begin()) {
                result = (*std::max_element(values.begin(), middle) + result) / 2.0;
            }
            return result;
        }

        // The tempo implied by a beat list, which is absent when fewer than two usable intervals
        // exist.
        bool bpmOf(const std::vector<double> &times, double &bpm) {
            if (times.size() < 2) {
                return false;
            }
            std::vector<double> gaps;
            gaps.reserve(times.size() - 1);
            for (std::size_t i = 1; i < times.size(); ++i) {
                const auto gap = times[i] - times[i - 1];
                if (gap > 1e-6) {
                    gaps.push_back(gap);
                }
            }
            if (gaps.empty()) {
                return false;
            }
            bpm = 60.0 / median(std::move(gaps));
            return true;
        }

        // Reflects a sample index into [0, size) without repeating the edge sample, folding
        // repeatedly so that an index far outside the audio still lands inside it.
        std::size_t reflectIndex(long long index, std::size_t size) {
            const long long period = 2 * static_cast<long long>(size) - 2;
            long long folded = (index < 0 ? -index : index) % period;
            if (folded >= static_cast<long long>(size)) {
                folded = period - folded;
            }
            return static_cast<std::size_t>(folded);
        }

        void sortUnique(std::vector<double> &values) {
            std::sort(values.begin(), values.end());
            values.erase(std::unique(values.begin(), values.end()), values.end());
        }

    }

    std::vector<int> chunkStarts(int frames, const Chunking &chunking) {
        std::vector<int> starts;
        const long long step =
            static_cast<long long>(chunking.frames) - 2LL * static_cast<long long>(chunking.border);
        if (frames <= 0 || step <= 0) {
            return starts;
        }
        const long long end = static_cast<long long>(frames) - chunking.border;
        for (long long start = -static_cast<long long>(chunking.border); start < end;
             start += step) {
            starts.push_back(static_cast<int>(start));
        }
        if (static_cast<long long>(frames) > step && !starts.empty()) {
            starts.back() =
                static_cast<int>(static_cast<long long>(frames) -
                                 (static_cast<long long>(chunking.frames) - chunking.border));
        }
        return starts;
    }

    std::vector<float> audioChunk(const float *samples, std::size_t size, int start,
                                  const Chunking &chunking) {
        std::vector<float> chunk;
        if (samples == nullptr || size < 2 || chunking.samples <= 0) {
            return chunk;
        }
        chunk.resize(static_cast<std::size_t>(chunking.samples));
        const long long base = static_cast<long long>(start) * chunking.hop - chunking.reflectPad;
        for (long long i = 0; i < chunking.samples; ++i) {
            chunk[static_cast<std::size_t>(i)] = samples[reflectIndex(base + i, size)];
        }
        return chunk;
    }

    std::vector<double> aggregate(const std::vector<std::vector<double>> &predictions,
                                  const std::vector<int> &starts, int frames,
                                  const Chunking &chunking) {
        std::vector<double> piece(static_cast<std::size_t>(std::max(frames, 0)), SENTINEL);
        const auto count = std::min(predictions.size(), starts.size());
        for (std::size_t k = count; k-- > 0;) {
            const int start = starts[k];
            const auto &prediction = predictions[k];
            const long long lo = static_cast<long long>(start) + chunking.border;
            const long long hi = static_cast<long long>(start) + chunking.frames - chunking.border;
            const long long first = std::max<long long>(lo, 0);
            const long long last = std::min<long long>(hi, frames);
            if (last <= first) {
                continue;
            }
            for (long long frame = first; frame < last; ++frame) {
                const long long index = frame - start;
                if (index >= 0 && static_cast<std::size_t>(index) < prediction.size()) {
                    piece[static_cast<std::size_t>(frame)] =
                        prediction[static_cast<std::size_t>(index)];
                }
            }
        }
        return piece;
    }

    std::vector<double> deduplicatePeaks(const std::vector<double> &peaks, int width) {
        std::vector<double> result;
        if (peaks.empty()) {
            return result;
        }
        result.reserve(peaks.size());
        // The peaks are frame indices, so truncation is the same as flooring them.
        double current = std::trunc(peaks.front());
        double previous = current;
        int merged = 1;
        for (std::size_t i = 1; i < peaks.size(); ++i) {
            const double next = std::trunc(peaks[i]);
            // Compare original candidates. Comparing with the running mean would split a
            // contiguous plateau as soon as the mean fell behind its next member.
            if (next - previous <= static_cast<double>(width)) {
                ++merged;
                current += (next - current) / static_cast<double>(merged);
                previous = next;
            } else {
                result.push_back(current);
                current = next;
                previous = next;
                merged = 1;
            }
        }
        result.push_back(current);
        return result;
    }

    std::vector<double> peakFrames(const std::vector<double> &logits, const Post &post) {
        std::vector<double> candidates;
        if (logits.empty()) {
            return candidates;
        }
        const int half = std::max(post.maxpoolWidth, 1) / 2;
        const auto last = static_cast<long long>(logits.size()) - 1;
        for (std::size_t i = 0; i < logits.size(); ++i) {
            double maximum = std::numeric_limits<double>::lowest();
            for (int offset = -half; offset <= half; ++offset) {
                const auto index =
                    std::clamp<long long>(static_cast<long long>(i) + offset, 0, last);
                maximum = std::max(maximum, logits[static_cast<std::size_t>(index)]);
            }
            if (logits[i] == maximum && logits[i] > post.minLogit) {
                candidates.push_back(static_cast<double>(i));
            }
        }
        return deduplicatePeaks(candidates, post.dedupWidth);
    }

    std::vector<double> interpolatePeaks(const std::vector<double> &peaks,
                                         const std::vector<double> &logits, double fps) {
        std::vector<double> times;
        times.reserve(peaks.size());
        if (peaks.empty()) {
            return times;
        }
        if (logits.size() < 3) {
            for (const auto peak : peaks) {
                times.push_back(peak / fps);
            }
            return times;
        }
        for (const auto peak : peaks) {
            const auto rounded = static_cast<long long>(std::llround(peak));
            if (rounded <= 0 || rounded >= static_cast<long long>(logits.size()) - 1) {
                times.push_back(peak / fps);
                continue;
            }
            const auto index = rounded;
            const double below = logits[static_cast<std::size_t>(index - 1)];
            const double at = logits[static_cast<std::size_t>(index)];
            const double above = logits[static_cast<std::size_t>(index + 1)];
            const double curvature = below - 2.0 * at + above;
            if (std::abs(curvature) <= 1e-9) {
                times.push_back(peak / fps);
                continue;
            }
            double delta = 0.5 * (below - above) / curvature;
            delta = std::clamp(delta, -0.5, 0.5);
            times.push_back((static_cast<double>(index) + delta) / fps);
        }
        return times;
    }

    Estimate tempoFromLogits(const std::vector<double> &beatLogits, const Post &post) {
        Estimate estimate;
        const auto peaks = peakFrames(beatLogits, post);
        estimate.beats = interpolatePeaks(peaks, beatLogits, post.fps);
        if (peaks.size() < 4) {
            // Three beats or fewer do not establish a grid, so the curve reports the beats it has
            // and no tempo.
            return estimate;
        }

        // The model sometimes reports beats and half beats as beats. Splitting the peaks into even
        // and odd ones and comparing the medians of their logits detects that pattern: the median
        // is used because the tails of the logits are heavy enough that a mean is pulled by a few
        // frames.
        std::vector<double> even;
        std::vector<double> odd;
        const auto last = static_cast<long long>(beatLogits.size()) - 1;
        for (std::size_t i = 0; i < peaks.size(); ++i) {
            const auto index = std::clamp<long long>(std::llround(peaks[i]), 0, last);
            auto &group = (i % 2 == 0) ? even : odd;
            group.push_back(beatLogits[static_cast<std::size_t>(index)]);
        }
        const double evenMedian = median(even);
        const double oddMedian = median(odd);

        std::vector<double> keep = peaks;
        if (evenMedian > 0 && oddMedian > 0) {
            const double logRatio = std::log2(evenMedian / oddMedian);
            if (std::abs(logRatio) >= post.foldLogRatio) {
                std::vector<double> candidate;
                for (std::size_t i = (logRatio > 0 ? 0 : 1); i < peaks.size(); i += 2) {
                    candidate.push_back(peaks[i]);
                }
                std::vector<double> allSeconds;
                std::vector<double> candidateSeconds;
                allSeconds.reserve(peaks.size());
                candidateSeconds.reserve(candidate.size());
                for (const auto peak : peaks) {
                    allSeconds.push_back(peak / post.fps);
                }
                for (const auto peak : candidate) {
                    candidateSeconds.push_back(peak / post.fps);
                }
                double allBpm = 0;
                double candidateBpm = 0;
                const bool haveAll = bpmOf(allSeconds, allBpm);
                const bool haveCandidate = bpmOf(candidateSeconds, candidateBpm);
                // The surviving subset has to imply twice the interval of the whole grid.
                // Otherwise the pattern is not an alternation of beats and half beats, and
                // halving it would invent a tempo that the curve does not show.
                if (candidate.size() >= 4 && haveAll && haveCandidate) {
                    const double ratio = allBpm / candidateBpm;
                    if (std::abs(std::log2(ratio) - 1.0) <= 0.25) {
                        keep = candidate;
                        estimate.folded = true;
                    }
                }
            }
        }

        estimate.beats = interpolatePeaks(keep, beatLogits, post.fps);
        double bpm = 0;
        if (bpmOf(estimate.beats, bpm) && bpm >= post.minBpm && bpm <= post.maxBpm) {
            estimate.hasBpm = true;
            estimate.bpm = bpm;
        }
        return estimate;
    }

    std::vector<double> snapToBeats(const std::vector<double> &times,
                                    const std::vector<double> &beats) {
        std::vector<double> result;
        result.reserve(times.size());
        if (beats.empty()) {
            result = times;
            sortUnique(result);
            return result;
        }
        for (const auto time : times) {
            const auto nearest =
                std::min_element(beats.begin(), beats.end(), [time](double left, double right) {
                    return std::abs(left - time) < std::abs(right - time);
                });
            result.push_back(*nearest);
        }
        sortUnique(result);
        return result;
    }

}
