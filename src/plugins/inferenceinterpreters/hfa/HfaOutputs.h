#ifndef OTTER_INFERENCEINTERPRETERS_HFA_HFAOUTPUTS_H
#define OTTER_INFERENCEINTERPRETERS_HFA_HFAOUTPUTS_H

#include <vector>

#include <synthrt/Support/Expected.h>

#include <onnxutil/OnnxSupport.h>

namespace otter::hfa {

    /// Reads a [1, classes, frames] tensor as one row of frames per class.
    ///
    /// Both classifiers return that shape, and the decode requires one row per class: the
    /// reference processes the classes of one frame at a time, and this layout allows the mask
    /// and the softmax over classes to operate on rows instead of gathering scattered values.
    ///
    /// \return One row per class, or \c AnalysisError::ModelFailed if \a tensor is null and
    ///         \c AnalysisError::ModelMismatch if it is not a float tensor, is not of shape
    ///         [1, classes, frames], carries a non-finite value or its element count disagrees
    ///         with its shape.
    srt::Expected<std::vector<std::vector<float>>>
        readClassFrames(const otter::onnx::TensorPtr &tensor, const char *what);

}

#endif // OTTER_INFERENCEINTERPRETERS_HFA_HFAOUTPUTS_H
