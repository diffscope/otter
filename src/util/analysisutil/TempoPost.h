#ifndef OTTER_ANALYSISUTIL_TEMPOPOST_H
#define OTTER_ANALYSISUTIL_TEMPOPOST_H

#include <cstddef>
#include <vector>

/// The chunking and post-processing that turn a beat tracker's frame logits into beat times.
///
/// Every function here is the model-independent half of a tempo analyzer: a variant supplies the
/// logits and the parameters its export was trained with, and these functions decide where the
/// beats are and which tempo the beat grid implies. Two variants that export the same graph
/// therefore agree on the result, and the arithmetic can be tested without a model.
///
/// This header is not part of the public API. It is not installed, and its functions are compiled
/// into the private static library analysisutil.
namespace otter::tempo {

    /// The frame and sample counts that a variant's export implies.
    struct Chunking {
        /// Output frames that one chunk covers.
        int frames = 1500;

        /// Frames at each end of a chunk that the neighbouring chunk owns. The overlap exists
        /// because a frame near a chunk boundary is predicted less reliably than one in the
        /// middle, and the fields are what the export was trained with.
        int border = 6;

        /// Samples that one chunk feeds to the model.
        int samples = 662083;

        /// Samples per output frame.
        int hop = 441;

        /// Samples by which the first frame is offset, which is the reflect padding of the front
        /// end.
        int reflectPad = 512;
    };

    /// The thresholds that turn frame logits into beat times.
    struct Post {
        /// Output frames per second.
        double fps = 50.0;

        /// Odd width of the centered maximum filter that a peak has to be the local maximum of.
        int maxpoolWidth = 7;

        /// Logit below which a frame is not a peak candidate.
        double minLogit = 0.0;

        /// Distance, in frames, below which adjacent peaks are averaged into one.
        int dedupWidth = 1;

        /// Tempo range outside which an estimate is reported as absent rather than absurd.
        double minBpm = 30.0;
        double maxBpm = 300.0;

        /// Threshold on the log ratio of the medians of the even and odd peaks above which the
        /// grid is halved, because the model reports both beats and half beats as beats.
        double foldLogRatio = 0.08;
    };

    /// Returns the frame index at which each chunk starts, in ascending order.
    ///
    /// The first chunk starts before the audio, and the last chunk is moved back so that it ends
    /// inside the audio instead of beyond it. A span shorter than one chunk yields one start.
    std::vector<int> chunkStarts(int frames, const Chunking &chunking);

    /// Returns the samples of the chunk that begins at \p start, in frames.
    ///
    /// Samples outside \p wave are read by reflecting the index at the ends, which is how the front
    /// end of the export was trained to treat the edges of a recording.
    std::vector<float> audioChunk(const float *samples, std::size_t size, int start,
                                  const Chunking &chunking);

    /// The same for a buffer that owns its samples.
    inline std::vector<float> audioChunk(const std::vector<float> &wave, int start,
                                         const Chunking &chunking) {
        return audioChunk(wave.data(), wave.size(), start, chunking);
    }

    /// Combines the predictions of every chunk into one curve of \p frames frames.
    ///
    /// A frame that more than one chunk covers takes the prediction of the earliest chunk, which is
    /// the rule the export's own aggregation uses. A frame that no chunk covers keeps the sentinel
    /// that this function starts from.
    std::vector<double> aggregate(const std::vector<std::vector<double>> &predictions,
                                  const std::vector<int> &starts, int frames,
                                  const Chunking &chunking);

    /// Returns the frames that are peaks of \p logits, as fractional frames.
    ///
    /// A peak is a frame that equals the maximum of the window around it and that is above the
    /// declared threshold. Peaks closer together than the deduplication width are averaged into
    /// one, because a single beat can produce a peak in adjacent frames.
    std::vector<double> peakFrames(const std::vector<double> &logits, const Post &post);

    /// Averages peaks that are closer together than \p width frames, in ascending order.
    std::vector<double> deduplicatePeaks(const std::vector<double> &peaks, int width);

    /// Moves each peak to the vertex of the parabola through its neighbours, in seconds.
    ///
    /// The correction removes the quantisation of the frame grid, which would otherwise limit the
    /// resolution of every interval and therefore of the tempo. A peak at the edge of the curve, or
    /// one whose neighbours give no curvature, keeps its frame position.
    std::vector<double> interpolatePeaks(const std::vector<double> &peaks,
                                         const std::vector<double> &logits, double fps);

    /// The beats and the tempo read from a beat curve.
    struct Estimate {
        /// Whether a tempo was reported. A span with too few beats, or one whose interval
        /// contradicts the tempo range, reports beats but no tempo.
        bool hasBpm = false;

        /// Tempo in beats per minute, valid when hasBpm is true.
        double bpm = 0;

        /// Beat times in seconds, in ascending order.
        std::vector<double> beats;

        /// Whether the grid was halved because the model reported beats and half beats.
        bool folded = false;
    };

    /// Reads the beats and the tempo that \p beatLogits implies.
    Estimate tempoFromLogits(const std::vector<double> &beatLogits, const Post &post);

    /// Moves each of \p times to the closest of \p beats, then drops duplicates.
    ///
    /// The result keeps the order of the input, and is empty when \p beats is empty only if
    /// \p times is empty as well; otherwise the times are returned unchanged and sorted.
    std::vector<double> snapToBeats(const std::vector<double> &times,
                                    const std::vector<double> &beats);

}

#endif // OTTER_ANALYSISUTIL_TEMPOPOST_H
