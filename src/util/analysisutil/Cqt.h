#ifndef OTTER_ANALYSISUTIL_CQT_H
#define OTTER_ANALYSISUTIL_CQT_H

#include <cstddef>
#include <vector>

/// The magnitude constant-Q transform that a key model's front end takes.
///
/// A key model whose features were computed with a library-specific transform is fed the same
/// numbers here: a set of geometrically spaced frequency bins, each analysed over its own window,
/// with the sample rate and the hop halving from one octave to the next, and the magnitude of the
/// complex response. The values are those of a transform of the same parameters, so a model
/// exported against this layout computes what it was trained to compute.
///
/// This header is not part of the public API. It is not installed, and its functions are compiled
/// into the private static library analysisutil.
namespace otter::cqt {

    /// The transform parameters, all of which belong to the model's export.
    struct Layout {
        /// Sample rate of the input.
        int sampleRate = 22050;

        /// Samples between adjacent frames at the input sample rate.
        int hop = 4096;

        /// Number of frequency bins, starting at \a fmin.
        int bins = 208;

        /// Number of bins per octave.
        int binsPerOctave = 24;

        /// Centre frequency of the first bin.
        ///
        /// The model's export starts four semitones below C1: note_to_hz("C1") * 2^(-4/12), with
        /// C1 = 32.70319566257483 Hz.
        double fmin = 25.95654359874657;
    };

    /// An alias for callers that name the transform explicitly.
    using CqtLayout = Layout;

    /// Returns the number of frames that \a samples samples yield.
    ///
    /// The count is the smallest frame count of the octaves, because the multirate analysis
    /// trims the octaves to a common length. It equals the count that a transform of the same
    /// parameters reports.
    std::size_t frameCount(std::size_t samples, const Layout &layout);

    /// The same count, as an alias.
    inline std::size_t frames(std::size_t samples, const Layout &layout) {
        return frameCount(samples, layout);
    }

    /// Returns the magnitude of the transform, with one row per bin and one column per frame.
    ///
    /// The result is laid out bin by bin: the frames of bin 0, then those of bin 1, and so on,
    /// which is the row-major order of the [1, bins, frames] tensor that a graph consuming the
    /// transform takes. A frame-major buffer would read as a transposed transform.
    std::vector<float> magnitude(const float *samples, std::size_t size, const Layout &layout);

    /// The same for a buffer that owns its samples.
    inline std::vector<float> magnitude(const std::vector<float> &samples, const Layout &layout) {
        return magnitude(samples.data(), samples.size(), layout);
    }

}

#endif // OTTER_ANALYSISUTIL_CQT_H
