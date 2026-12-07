#ifndef OTTER_ANALYSISUTIL_SPECTROGRAM_H
#define OTTER_ANALYSISUTIL_SPECTROGRAM_H

#include <cstddef>
#include <vector>

/// The magnitude spectrogram that a key model's front end takes.
///
/// A key model whose features were computed with a library-specific transform is fed the same
/// numbers here: a Hann window, a centred frame grid, zero padding at the ends, and the magnitude
/// of the one-sided transform. The values are those of a short-time transform of the same
/// parameters, so a model exported against this layout computes what it was trained to compute.
///
/// This header is not part of the public API. It is not installed, and its functions are compiled
/// into the private static library analysisutil.
namespace otter::spectrogram {

    /// The transform parameters, all of which belong to the model's export.
    struct Layout {
        /// Transform length in samples.
        int fftSize = 32768;

        /// Samples between adjacent frames.
        int hop = 4096;

        /// Whether the frame grid is centred on the audio, which pads the audio by half a transform
        /// length at both ends.
        bool center = true;
    };

    /// Returns the number of frames that \a samples samples yield.
    ///
    /// A centred grid emits one frame per hop plus the frame at the start, which is the count that
    /// a centred transform of the same parameters reports.
    std::size_t frameCount(std::size_t samples, const Layout &layout);

    /// Returns the one-sided magnitude spectrum, as (fftSize / 2 + 1) bins of \a frameCount frames.
    ///
    /// The result is laid out bin by bin: the frames of bin 0, then those of bin 1, and so on,
    /// which is the row-major order of the [1, bins, frames] tensor that a graph consuming the
    /// spectrogram takes. A frame-major buffer would read as a transposed spectrogram.
    std::vector<float> magnitude(const float *samples, std::size_t size, const Layout &layout);

    /// The same for a buffer that owns its samples.
    inline std::vector<float> magnitude(const std::vector<float> &samples, const Layout &layout) {
        return magnitude(samples.data(), samples.size(), layout);
    }

}

#endif // OTTER_ANALYSISUTIL_SPECTROGRAM_H
