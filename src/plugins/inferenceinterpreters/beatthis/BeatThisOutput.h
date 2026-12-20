#ifndef OTTER_INFERENCEINTERPRETERS_BEATTHIS_BEATTHISOUTPUT_H
#define OTTER_INFERENCEINTERPRETERS_BEATTHIS_BEATTHISOUTPUT_H

#include <vector>

#include <synthrt/Support/Expected.h>

#include <onnxutil/OnnxSupport.h>

namespace otter::beatthis {

    /// Reads one chunk's raw logits as one prediction per frame that the chunk covers.
    ///
    /// \param tensor the model output, shaped [1, frames]
    /// \param frames the number of output frames that one chunk covers
    /// \param what names the output in error messages, as in <tt>beat_logits</tt>
    /// \return The predictions, or \c AnalysisError::ModelFailed if \a tensor is null and
    ///         \c AnalysisError::ModelMismatch if it is not a float tensor of shape
    ///         [1, frames] or carries a non-finite value.
    srt::Expected<std::vector<double>>
        readChunkLogits(const otter::onnx::TensorPtr &tensor, int frames, const char *what);

}

#endif // OTTER_INFERENCEINTERPRETERS_BEATTHIS_BEATTHISOUTPUT_H
