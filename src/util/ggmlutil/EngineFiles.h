#ifndef OTTER_GGMLUTIL_ENGINEFILES_H
#define OTTER_GGMLUTIL_ENGINEFILES_H

#include <filesystem>
#include <string>
#include <vector>

#include <synthrt/Support/Expected.h>

/// The files that the providers driving a ggml engine hand the engine: the mono float32 WAV file of
/// an execution and the scratch directory the files of one execution live in.
///
/// This namespace is implemented by the private static library ggmlutil of this tree, which each
/// ggml provider links. The child process of the engine is a stdc::Popen of each provider.
namespace otter::ggml {

    /// Writes \a samples, one channel, as a float32 WAV file at \a sampleRate.
    ///
    /// The engines read WAV files of their own, so the file carries the samples through unchanged.
    ///
    /// \return An \c InvalidArgument error if \a sampleRate is not positive or the payload would
    ///         not fit the 32-bit size fields of the WAV header, or a file error if the file
    ///         cannot be created or written.
    srt::Expected<void> writeWav(const std::filesystem::path &path,
                                 const std::vector<float> &samples, int sampleRate);

    /// Creates a scratch directory of one execution, named \a name under the system's temporary
    /// directory and newly created for this call. An existing directory is never reused, because
    /// another execution may still hold files in it. The caller removes it, best effort, when the
    /// execution is over.
    srt::Expected<std::filesystem::path> makeScratchDirectory(const std::string &name);

    /// Removes a scratch directory and everything it still holds, reporting nothing: the leftovers
    /// of one execution are never worth a failed one.
    void removeScratchDirectory(const std::filesystem::path &path);

}

#endif // OTTER_GGMLUTIL_ENGINEFILES_H
