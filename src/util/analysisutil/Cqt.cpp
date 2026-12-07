#include <analysisutil/Cqt.h>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <limits>
#include <vector>

namespace otter::cqt {

    namespace {

        constexpr double PI = 3.14159265358979323846;

        // The bandwidth of a periodic Hann window, which the reference transform uses to place
        // the upper edge of the highest filter.
        constexpr double HANN_BANDWIDTH = 1.50018310546875;

        // The fraction of each filter's L1 norm that the reference transform discards.
        constexpr double SPARSITY = 0.01;

        // The half-band filter that halves the sample rate, stored from the centre outwards
        // because the response is symmetric. Its taps are the response of the resampler that the
        // reference transform uses for its multirate analysis, measured for a 2:1 rate change.
        // They are fixed coefficients rather than a windowed-sinc design because the passband
        // ripple of an independently designed filter is larger than the agreement this transform
        // targets. The response beyond 256 samples is below 3e-8.
        constexpr std::size_t DECIMATION_HALF = 256;
        constexpr double DECIMATION_KERNEL[DECIMATION_HALF + 1] = {
            0.4784359335899353,      0.31752711534500122,     0.021483933553099632,
            -0.10376474261283875,    -0.021244768984615803,   0.059796467423439026,
            0.020850462839007378,    -0.040127851068973541,   -0.02030736580491066,
            0.028608450666069984,    0.019624168984591961,    -0.020845245569944382,
            -0.018811717629432678,   0.015157149638980627,    0.017882766202092171,
            -0.010765793267637491,   -0.01685171015560627,    0.0072631987277418375,
            0.015734273940324783,    -0.0044155807700008154,  -0.014547174330800772,
            0.0020792417926713824,   0.013307779096066952,    -0.00016030948609113693,
            -0.012033748440444469,   -0.0014061712427064776,  0.010742679703980684,
            0.0026677960995584726,   -0.0094517804682254791,  -0.0036615084391087294,
            0.0081775267608463764,   0.0044176308438181877,   -0.0069353787694126368,
            -0.0049623467493802309,  0.0057395282201468945,   0.0053191934712231159,
            -0.0046026522759348154,  -0.0055100149475038052,  0.003535751486197114,
            0.0055554937571287155,   -0.0025480043841525912,  -0.0054754314478486776,
            0.0016466843080706894,   0.0052888877689838409,   -0.00083712089690379798,
            -0.0050141597166657448,  0.00012269409489817917,  0.0046687498688697815,
            0.00049510260578244925,  -0.0042692453134804964,  -0.0010165771818719804,
            0.003831198439002037,    0.0014437149511650205,   -0.0033690216951072216,
            -0.0017800239147618413,  0.0028958407929167151,   0.0020303484052419662,
            -0.0024234148440882564,  -0.0022006604121997952,  0.0019620631355792284,
            0.0022978616179898381,   -0.0015206044772639871,  -0.0023295501014217734,
            0.0011063455604016781,   0.0023037982173264027,   -0.0007250961207319051,
            -0.0022289622575044632,  0.00038118130760267377,  0.0021134269190952182,
            -7.7558925113407895e-05, -0.0019654654897749424,  -0.00018414863734506071,
            0.0017930514295585454,   0.00040350586641579866,  -0.0016036918386816978,
            -0.00058113443083129823, 0.0014043411938473582,   0.00071859738091006875,
            -0.0012012662482447922,  -0.00081823198706842959, 0.00099999667145311832,
            0.00088300410425290465,  -0.00080527702812105417, -0.00091635435819625854,
            0.0006210317078512162,   0.00092205399414524436,  -0.00045037428208161145,
            -0.00090406331582926214, 0.00029563985299319029,  0.00086640188237652183,
            -0.00015841074491618201, -0.00081304123159497976, 3.9579172153025866e-05,
            0.00074779803981073201,  6.0580470744753256e-05,  -0.00067425612360239029,
            -0.00014235205890145153, 0.00059567610151134431,  0.00020646079792641103,
            -0.00051500776316970587, -0.00025403470499441028, 0.00043477932922542095,
            0.00028647837461903691,  -0.00035712422686628997, -0.00030540706939063966,
            0.00028377845592331141,  0.00031258244416676462,  -0.00021606480731861666,
            -0.00030980609881225973, 0.00015494861145270988,  0.00029888986318837851,
            -0.00010102727173944004, -0.00028159008070360869, 5.4591089792666025e-05,
            0.00025956396711990237,  -1.5658279153285548e-05, -0.00023432138550560921,
            -1.5989095118129626e-05, 0.0002072201605187729,   4.075396282132715e-05,
            -0.00017943597049452364, -5.9183112171012908e-05, 0.00015195619198493659,
            7.1926660893950611e-05,  -0.00012558471644297242, -7.9697587352711707e-05,
            0.0001009397856250871,   8.3242142864037305e-05,  -7.846668449928984e-05,
            -8.3313439972698689e-05, 5.8458572311792523e-05,  8.0604771937942132e-05,
            -4.1065719415200874e-05, -7.5811767601408064e-05, 2.6324881218897644e-05,
            6.953785486984998e-05,   -1.4167545486998279e-05, -6.2322964367922395e-05,
            4.4504490688268561e-06,  5.4639025620417669e-05,  3.0269947046690504e-06,
            -4.6863515308359638e-05, -8.5043338913237676e-06, 3.9308069972321391e-05,
            1.2247522136021871e-05,  -3.2198615372180939e-05, -1.4521388493449194e-05,
            2.5705178813950624e-05,  1.5598687241435982e-05,  -1.9933533621951938e-05,
            -1.5733168766018935e-05, 1.492940828029532e-05,   1.5154850188991986e-05,
            -1.0706251487135887e-05, -1.4079694665269926e-05, 7.2377733886241913e-06,
            1.2676391179411439e-05,  -4.473483841138659e-06,  -1.1100583833467681e-05,
            2.346956534893252e-06,   9.4710521807428449e-06,  -7.6926886549699702e-07,
            -7.8790417319396511e-06, -3.3581534353288589e-07, 6.3881573169055628e-06,
            1.0502316740712558e-06,  -5.0463290790503379e-06, -1.4583290521841263e-06,
            3.8778014186391374e-06,  1.6347991049769917e-06,  -2.8892449108752771e-06,
            -1.642576989979716e-06,  2.0803851157324971e-06,  1.5376467672467697e-06,
            -1.4364075013872935e-06, -1.3600064221463981e-06, 9.4618576440552715e-07,
            1.1546376299520489e-06,  -5.8020771120936843e-07, -9.355293570934009e-07,
            3.239576784608289e-07,   7.2743878831715847e-07,  -1.5279361775810685e-07,
            -5.4485136047333071e-07, 4.4938902377111845e-08,  3.8888687470262084e-07,
            1.1315215431295655e-08,  -2.6254416241044964e-07, -3.5171261458799563e-08,
            1.671278226922368e-07,   4.1481449386537861e-08,  -9.880618279112241e-08,
            -3.8644451194613794e-08, 4.4935017484704076e-08,  2.5119565094655627e-08,
            -9.8839567641562098e-09, -3.1441743653104481e-10, 5.671287661712654e-09,
            -4.8524730900112445e-09, -1.6869879937431165e-09, 4.3002836846994796e-09,
            -6.9702937866011894e-10, -7.1287769021211034e-09, 1.4112588875292431e-09,
            6.2143254986324337e-09,  -2.5658795088645547e-09, -4.1908294612369446e-09,
            3.5434155609692652e-09,  5.1072404083640777e-09,  -3.9015002339937155e-09,
            -2.8808030960725262e-10, 4.6758776850452932e-09,  4.695845379210084e-10,
            -4.8392944096420365e-09, -1.9492915614982564e-10, 2.7963742987857643e-09,
            -3.3370639584973105e-10, -5.4311740660395458e-09, 2.0044832460541784e-09,
            5.5519042696516863e-09,  -1.3292196232583819e-09, -2.9138274015849674e-09,
            2.8784390426750406e-09,  5.4799237925173827e-09,  -2.8517137540262638e-09,
            9.2150598263174288e-10,  4.2979715342283953e-09,  3.7334034752589673e-09,
            -3.075365628824045e-09,  -7.6756789813003934e-10, 2.9634830145397473e-09,
            1.2371870194982648e-10,  -3.0057034638986124e-09, -8.4856846549463683e-10,
            4.2636252306493816e-09,  3.4812897009572907e-10,  -2.7418255443834028e-09,
            1.3518423047642614e-09,  3.0824994778910764e-09,  -1.8175728422331616e-09,
            -3.6729713714933609e-09, 4.804754927256738e-10,   3.0454307964333793e-09,
            -2.9787456945484792e-09, -2.1657122761808978e-09, 1.5917074880356097e-09,
            2.8551746522609278e-09,  -2.0099929498584856e-09, -4.7057571173070301e-09,
            2.2806062593971888e-11,  1.9623598301876655e-09,  -2.1989357001928056e-09,
            -3.0480087342965589e-09, 1.8061510065336961e-09,  2.6026224508868268e-09,
            -1.0480221135367174e-09, -9.9695352528961223e-09,
        };

        // In-place iterative radix-2 transform. The length has to be a power of two, which the
        // layout guarantees by construction of the analysis lengths.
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

        // A periodic Hann window, which is the window that the reference transform applies to
        // each basis filter.
        double hann(std::size_t index, std::size_t size) {
            return 0.5 - 0.5 * std::cos(2.0 * PI * static_cast<double>(index) /
                                        static_cast<double>(size));
        }

        bool isPowerOfTwo(int value) {
            return value > 0 && (value & (value - 1)) == 0;
        }

        int nextPowerOfTwo(double length) {
            if (!(length > 0.0)) {
                return 0;
            }
            const int exponent = static_cast<int>(std::ceil(std::log2(length)));
            if (exponent < 1 || exponent > 20) {
                return 0;
            }
            return 1 << exponent;
        }

        // The equal-tempered grid of cqt_frequencies: fmin * 2^(k / binsPerOctave). The ratios
        // are built octave by octave and sorted, which is the way the reference transform builds
        // the same grid.
        std::vector<double> frequencies(const Layout &layout) {
            const int octaves = (layout.bins + layout.binsPerOctave - 1) / layout.binsPerOctave;
            std::vector<double> ratios;
            ratios.reserve(static_cast<std::size_t>(octaves) *
                           static_cast<std::size_t>(layout.binsPerOctave));
            for (int octave = 0; octave < octaves; ++octave) {
                for (int step = 0; step < layout.binsPerOctave; ++step) {
                    ratios.push_back(std::pow(2.0, octave) *
                                     std::pow(2.0, static_cast<double>(step) /
                                                       static_cast<double>(layout.binsPerOctave)));
                }
            }
            ratios.resize(static_cast<std::size_t>(layout.bins));
            std::sort(ratios.begin(), ratios.end());
            for (auto &ratio : ratios) {
                ratio *= layout.fmin;
            }
            return ratios;
        }

        // The relative bandwidth around each frequency: twice the relative difference between the
        // neighbouring frequencies, reflected at the ends.
        std::vector<double> relativeBandwidth(const std::vector<double> &freqs, int binsPerOctave) {
            const auto count = freqs.size();
            std::vector<double> alpha(count);
            if (count < 2) {
                const double octave = std::pow(2.0, 2.0 / static_cast<double>(binsPerOctave));
                alpha[0] = (octave - 1.0) / (octave + 1.0);
                return alpha;
            }
            std::vector<double> logFreqs(count);
            for (std::size_t i = 0; i < count; ++i) {
                logFreqs[i] = std::log2(freqs[i]);
            }
            std::vector<double> bandwidth(count);
            bandwidth[0] = 1.0 / (logFreqs[1] - logFreqs[0]);
            bandwidth[count - 1] = 1.0 / (logFreqs[count - 1] - logFreqs[count - 2]);
            for (std::size_t i = 1; i + 1 < count; ++i) {
                bandwidth[i] = 2.0 / (logFreqs[i + 1] - logFreqs[i - 1]);
            }
            for (std::size_t i = 0; i < count; ++i) {
                const double octave = std::pow(2.0, 2.0 / bandwidth[i]);
                alpha[i] = (octave - 1.0) / (octave + 1.0);
            }
            return alpha;
        }

        std::vector<double> filterLengths(const std::vector<double> &freqs,
                                          const std::vector<double> &alpha, double sampleRate) {
            std::vector<double> lengths(freqs.size());
            for (std::size_t i = 0; i < freqs.size(); ++i) {
                lengths[i] = (1.0 / alpha[i]) * sampleRate / freqs[i];
            }
            return lengths;
        }

        // Discards the smallest entries of a row until the discarded magnitude is the given
        // fraction of the row's L1 norm, which is the sparsification that the reference transform
        // applies to its basis.
        void sparsify(std::vector<std::complex<double>> &row) {
            std::vector<double> mags(row.size());
            double norm = 0.0;
            for (std::size_t i = 0; i < row.size(); ++i) {
                mags[i] = std::abs(row[i]);
                norm += mags[i];
            }
            if (!(norm > 0.0)) {
                return;
            }
            std::vector<double> sorted = mags;
            std::sort(sorted.begin(), sorted.end());
            double cumulative = 0.0;
            double threshold = sorted.front();
            for (std::size_t i = 0; i < sorted.size(); ++i) {
                cumulative += sorted[i] / norm;
                if (cumulative >= SPARSITY) {
                    threshold = sorted[i];
                    break;
                }
            }
            for (std::size_t i = 0; i < row.size(); ++i) {
                if (mags[i] < threshold) {
                    row[i] = std::complex<double>(0.0, 0.0);
                }
            }
        }

        // The frequency-domain basis of one octave. Each row covers the non-negative frequencies
        // of the octave's transform length.
        struct Basis {
            int fftSize = 0;
            std::vector<std::vector<std::complex<double>>> rows;
        };

        Basis buildBasis(const double *freqs, const double *alpha, int count, double sampleRate,
                         double gain) {
            Basis basis;
            std::vector<double> lengths(static_cast<std::size_t>(count));
            double maxLength = 0.0;
            for (int k = 0; k < count; ++k) {
                lengths[static_cast<std::size_t>(k)] = (1.0 / alpha[k]) * sampleRate / freqs[k];
                maxLength = std::max(maxLength, lengths[static_cast<std::size_t>(k)]);
            }
            basis.fftSize = nextPowerOfTwo(maxLength);
            if (!isPowerOfTwo(basis.fftSize)) {
                return basis;
            }
            const auto bins = static_cast<std::size_t>(basis.fftSize / 2 + 1);
            basis.rows.resize(static_cast<std::size_t>(count));
            std::vector<std::complex<double>> buffer(static_cast<std::size_t>(basis.fftSize));
            for (int k = 0; k < count; ++k) {
                std::fill(buffer.begin(), buffer.end(), std::complex<double>(0.0, 0.0));
                const double length = lengths[static_cast<std::size_t>(k)];
                const int start = static_cast<int>(std::floor(-length / 2.0));
                const int stop = static_cast<int>(std::floor(length / 2.0));
                const int size = stop - start;
                const int offset = (basis.fftSize - size) / 2;
                double norm = 0.0;
                for (int i = 0; i < size; ++i) {
                    const double sample = static_cast<double>(start + i);
                    const double phase = sample * 2.0 * PI * freqs[k] / sampleRate;
                    const double window =
                        hann(static_cast<std::size_t>(i), static_cast<std::size_t>(size));
                    const std::complex<double> value(std::cos(phase) * window,
                                                     std::sin(phase) * window);
                    buffer[static_cast<std::size_t>(offset + i)] = value;
                    norm += std::abs(value);
                }
                const double scale = length / static_cast<double>(basis.fftSize);
                if (norm > 0.0) {
                    for (int i = 0; i < size; ++i) {
                        auto &value = buffer[static_cast<std::size_t>(offset + i)];
                        value /= norm;
                        value *= scale;
                    }
                }
                transform(buffer);
                std::vector<std::complex<double>> row(bins);
                for (std::size_t i = 0; i < bins; ++i) {
                    row[i] = buffer[i];
                }
                sparsify(row);
                for (auto &value : row) {
                    value *= gain;
                }
                basis.rows[static_cast<std::size_t>(k)] = std::move(row);
            }
            return basis;
        }

        // One 2:1 decimation with the half-band filter, with the amplitude that a scaled resample
        // of this ratio applies.
        std::vector<double> decimate(const std::vector<double> &input) {
            const std::size_t size = input.size();
            const std::size_t count = (size + 1) / 2;
            const double gain = std::sqrt(2.0);
            std::vector<double> output(count, 0.0);
            for (std::size_t frame = 0; frame < count; ++frame) {
                const auto centre = static_cast<long long>(2 * frame);
                double value = DECIMATION_KERNEL[0] * input[static_cast<std::size_t>(centre)];
                for (std::size_t tap = 1; tap <= DECIMATION_HALF; ++tap) {
                    const long long left = centre - static_cast<long long>(tap);
                    const long long right = centre + static_cast<long long>(tap);
                    if (left >= 0) {
                        value += DECIMATION_KERNEL[tap] * input[static_cast<std::size_t>(left)];
                    }
                    if (right < static_cast<long long>(size)) {
                        value += DECIMATION_KERNEL[tap] * input[static_cast<std::size_t>(right)];
                    }
                }
                output[frame] = value * gain;
            }
            return output;
        }

        int twoFactors(int value) {
            if (value <= 0) {
                return 0;
            }
            int count = 0;
            while (value % 2 == 0) {
                ++count;
                value /= 2;
            }
            return count;
        }

        // The number of 2:1 decimations before the octave loop, which keeps the highest filter
        // below the Nyquist frequency.
        int earlyDownsampleCount(double nyquist, double cutoff, int hop, int octaves) {
            const int count1 =
                std::max(0, static_cast<int>(std::ceil(std::log2(nyquist / cutoff)) - 1) - 1);
            const int count2 = std::max(0, twoFactors(hop) - octaves + 1);
            return std::min(count1, count2);
        }

        struct Analysis {
            std::vector<double> freqs;
            std::vector<double> alpha;
            int octaves = 0;
            int filters = 0;
            int early = 0;
            bool valid = false;
        };

        Analysis analyze(const Layout &layout) {
            Analysis analysis;
            if (layout.sampleRate <= 0 || layout.hop <= 0 || layout.bins <= 0 ||
                layout.binsPerOctave <= 0 || !(layout.fmin > 0.0)) {
                return analysis;
            }
            analysis.octaves = (layout.bins + layout.binsPerOctave - 1) / layout.binsPerOctave;
            analysis.filters = std::min(layout.binsPerOctave, layout.bins);
            analysis.freqs = frequencies(layout);
            analysis.alpha = relativeBandwidth(analysis.freqs, layout.binsPerOctave);
            double cutoff = 0.0;
            for (std::size_t i = 0; i < analysis.freqs.size(); ++i) {
                cutoff =
                    std::max(cutoff, analysis.freqs[i] *
                                         (1.0 + 0.5 * HANN_BANDWIDTH / (1.0 / analysis.alpha[i])));
            }
            const double nyquist = static_cast<double>(layout.sampleRate) / 2.0;
            if (cutoff > nyquist) {
                return analysis;
            }
            analysis.early = earlyDownsampleCount(nyquist, cutoff, layout.hop, analysis.octaves);
            analysis.valid = true;
            return analysis;
        }

        std::size_t octaveFrames(std::size_t samples, int hop, int octaves) {
            std::size_t least = std::numeric_limits<std::size_t>::max();
            for (int i = 0; i < octaves; ++i) {
                const auto frames = 1 + samples / static_cast<std::size_t>(hop);
                least = std::min(least, frames);
                if (hop % 2 == 0) {
                    hop /= 2;
                    samples = (samples + 1) / 2;
                }
            }
            return least == std::numeric_limits<std::size_t>::max() ? 0 : least;
        }

    }

    std::size_t frameCount(std::size_t samples, const Layout &layout) {
        if (samples == 0) {
            return 0;
        }
        const auto analysis = analyze(layout);
        if (!analysis.valid) {
            return 0;
        }
        std::size_t count = samples;
        int hop = layout.hop;
        if (analysis.early > 0) {
            const auto factor = static_cast<std::size_t>(1) << analysis.early;
            if (count < factor) {
                return 0;
            }
            count = (count + factor - 1) / factor;
            hop >>= analysis.early;
        }
        return octaveFrames(count, hop, analysis.octaves);
    }

    std::vector<float> magnitude(const float *samples, std::size_t size, const Layout &layout) {
        std::vector<float> result;
        if (samples == nullptr || size == 0) {
            return result;
        }
        const auto analysis = analyze(layout);
        if (!analysis.valid) {
            return result;
        }
        int hop = layout.hop;
        double sampleRate = static_cast<double>(layout.sampleRate);
        if (analysis.early > 0) {
            const auto factor = static_cast<std::size_t>(1) << analysis.early;
            if (size < factor) {
                return result;
            }
            hop >>= analysis.early;
            sampleRate /= static_cast<double>(factor);
        }
        const double baseRate = sampleRate;
        std::vector<double> audio(samples, samples + size);
        for (int i = 0; i < analysis.early; ++i) {
            audio = decimate(audio);
        }
        const auto finalLengths = filterLengths(analysis.freqs, analysis.alpha, baseRate);
        std::vector<std::vector<std::complex<double>>> responses;
        std::vector<int> responseRows;
        std::vector<std::size_t> responseFrames;
        std::size_t frames = std::numeric_limits<std::size_t>::max();
        for (int octave = 0; octave < analysis.octaves; ++octave) {
            const int end = std::max(0, layout.bins - octave * analysis.filters);
            const int begin = std::max(0, end - analysis.filters);
            const int rows = end - begin;
            if (rows <= 0) {
                break;
            }
            const double gain = std::sqrt(baseRate / sampleRate);
            const auto basis = buildBasis(analysis.freqs.data() + begin,
                                          analysis.alpha.data() + begin, rows, sampleRate, gain);
            if (!isPowerOfTwo(basis.fftSize)) {
                return result;
            }
            const auto spectrumBins = static_cast<std::size_t>(basis.fftSize / 2 + 1);
            const auto localFrames = 1 + audio.size() / static_cast<std::size_t>(hop);
            std::vector<std::complex<double>> row(localFrames * static_cast<std::size_t>(rows));
            std::vector<std::complex<double>> buffer(static_cast<std::size_t>(basis.fftSize));
            for (std::size_t frame = 0; frame < localFrames; ++frame) {
                for (std::size_t i = 0; i < buffer.size(); ++i) {
                    const auto at =
                        static_cast<long long>(frame * static_cast<std::size_t>(hop) + i) -
                        static_cast<long long>(basis.fftSize / 2);
                    const double value = at >= 0 && at < static_cast<long long>(audio.size())
                                             ? audio[static_cast<std::size_t>(at)]
                                             : 0.0;
                    buffer[i] = std::complex<double>(value, 0.0);
                }
                transform(buffer);
                for (int k = 0; k < rows; ++k) {
                    std::complex<double> sum(0.0, 0.0);
                    const auto &coeffs = basis.rows[static_cast<std::size_t>(k)];
                    for (std::size_t i = 0; i < spectrumBins; ++i) {
                        sum += coeffs[i] * buffer[i];
                    }
                    row[static_cast<std::size_t>(k) * localFrames + frame] = sum;
                }
            }
            responses.push_back(std::move(row));
            responseRows.push_back(rows);
            responseFrames.push_back(localFrames);
            frames = std::min(frames, localFrames);
            if (octave + 1 < analysis.octaves && hop % 2 == 0) {
                audio = decimate(audio);
                hop /= 2;
                sampleRate /= 2.0;
            }
        }
        if (responses.empty() || frames == std::numeric_limits<std::size_t>::max() || frames == 0) {
            return result;
        }
        const auto binCount = static_cast<std::size_t>(layout.bins);
        result.assign(binCount * frames, 0.0f);
        int remaining = layout.bins;
        for (std::size_t index = 0; index < responses.size(); ++index) {
            const int rows = responseRows[index];
            const int taken = std::min(remaining, rows);
            if (taken <= 0) {
                break;
            }
            const int localStart = rows - taken;
            const int globalStart = remaining - taken;
            const auto &row = responses[index];
            for (int k = 0; k < taken; ++k) {
                const int global = globalStart + k;
                const double scale =
                    1.0 / std::sqrt(finalLengths[static_cast<std::size_t>(global)]);
                for (std::size_t frame = 0; frame < frames; ++frame) {
                    const auto value =
                        row[static_cast<std::size_t>(localStart + k) * responseFrames[index] +
                            frame];
                    result[static_cast<std::size_t>(global) * frames + frame] =
                        static_cast<float>(std::abs(value) * scale);
                }
            }
            remaining -= rows;
        }
        return result;
    }

}
