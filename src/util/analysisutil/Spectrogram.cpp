#include <analysisutil/Spectrogram.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <vector>

namespace otter::spectrogram {

    namespace {

        constexpr double PI = 3.14159265358979323846;

        // In-place iterative radix-2 transform. The length has to be a power of two, which the
        // layout guarantees by construction of the model's export.
        void transform(std::vector<std::complex<double>> &values) {
            const auto size = values.size();
            for (std::size_t i = 1, j = 0; i < size; ++i) {
                std::size_t bit = size >> 1;
                for (; (j & bit) != 0; bit >>= 1) {
                    j ^= bit;
                }
                j ^= bit;
                if (i < j) {
                    std::swap(values[i], values[j]);
                }
            }
            for (std::size_t length = 2; length <= size; length <<= 1) {
                const auto angle = -2.0 * PI / static_cast<double>(length);
                const std::complex<double> step(std::cos(angle), std::sin(angle));
                for (std::size_t start = 0; start < size; start += length) {
                    std::complex<double> factor(1.0, 0.0);
                    for (std::size_t k = 0; k < length / 2; ++k) {
                        const auto left = values[start + k];
                        const auto right = values[start + k + length / 2] * factor;
                        values[start + k] = left + right;
                        values[start + k + length / 2] = left - right;
                        factor *= step;
                    }
                }
            }
        }

        // A periodic Hann window, which is the window that a short-time transform uses.
        std::vector<double> hann(int size) {
            std::vector<double> window(static_cast<std::size_t>(size));
            for (int i = 0; i < size; ++i) {
                window[static_cast<std::size_t>(i)] =
                    0.5 - 0.5 * std::cos(2.0 * PI * static_cast<double>(i) / size);
            }
            return window;
        }

        bool isPowerOfTwo(int value) {
            return value > 0 && (value & (value - 1)) == 0;
        }

    }

    std::size_t frameCount(std::size_t samples, const Layout &layout) {
        if (samples == 0 || layout.hop <= 0 || layout.fftSize <= 0) {
            return 0;
        }
        const auto padding = layout.center ? static_cast<std::size_t>(layout.fftSize / 2) : 0;
        const auto padded = samples + 2 * padding;
        if (padded < static_cast<std::size_t>(layout.fftSize)) {
            return 0;
        }
        return 1 + (padded - static_cast<std::size_t>(layout.fftSize)) /
                       static_cast<std::size_t>(layout.hop);
    }

    std::vector<float> magnitude(const float *samples, std::size_t size, const Layout &layout) {
        std::vector<float> result;
        if (samples == nullptr || size == 0 || !isPowerOfTwo(layout.fftSize) || layout.hop <= 0) {
            return result;
        }
        const auto frames = frameCount(size, layout);
        const auto bins = static_cast<std::size_t>(layout.fftSize / 2 + 1);
        if (frames == 0) {
            return result;
        }
        const auto padding = layout.center ? static_cast<std::size_t>(layout.fftSize / 2) : 0;
        const auto window = hann(layout.fftSize);
        result.resize(frames * bins);

        std::vector<std::complex<double>> buffer(static_cast<std::size_t>(layout.fftSize));
        for (std::size_t frame = 0; frame < frames; ++frame) {
            const auto origin = frame * static_cast<std::size_t>(layout.hop);
            for (std::size_t i = 0; i < buffer.size(); ++i) {
                const auto at = origin + i;
                // The padding is zero, so a sample outside the audio contributes nothing.
                const bool inside = at >= padding && at - padding < size;
                const double value = inside ? static_cast<double>(samples[at - padding]) : 0.0;
                buffer[i] = std::complex<double>(value * window[i], 0.0);
            }
            transform(buffer);
            for (std::size_t bin = 0; bin < bins; ++bin) {
                // Bin by bin, which is the row-major order of the [1, bins, frames] tensor that
                // the graph takes.
                result[bin * frames + frame] = static_cast<float>(std::abs(buffer[bin]));
            }
        }
        return result;
    }

}
