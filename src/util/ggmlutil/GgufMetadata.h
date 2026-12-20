#ifndef OTTER_GGMLUTIL_GGUFMETADATA_H
#define OTTER_GGMLUTIL_GGUFMETADATA_H

#include <cstdint>
#include <filesystem>
#include <iosfwd>
#include <map>
#include <string>
#include <string_view>

#include <synthrt/Support/Expected.h>

/// The metadata block of a GGUF model, read without its tensors.
///
/// The two ggml providers compare the facts a declaration states about a model with the metadata
/// the model itself carries. Only the header and the key-value block are read, so reading the
/// metadata of a large model touches a small prefix of the file. The layout is the one
/// scripts/read-ggml-metadata.py reads: GGUF version 2 or later, little-endian scalars, strings
/// with a 64-bit byte length and arrays with a 32-bit element type and a 64-bit element count.
///
/// Scalar and string values keep their declared GGUF type. An array is checked for well-formedness
/// and skipped instead of being stored, so reading an array key as a scalar or a string reports a
/// type error.
namespace otter::ggml {

    class GgufMetadata {
    public:
        /// Reads the metadata of the GGUF file at \a path.
        ///
        /// \return The metadata, an \c InvalidFormat error if the file is not a supported GGUF file
        ///         or its metadata is malformed or truncated, or a file error if the file cannot
        ///         be opened.
        static srt::Expected<GgufMetadata> read(const std::filesystem::path &path);

        /// Whether the metadata carries \a key.
        bool contains(std::string_view key) const;

        /// Reads the integer value of \a key.
        ///
        /// \return The value, or an \c InvalidFormat error if the key is missing, holds another
        ///         type, or does not fit \c std::int64_t.
        srt::Expected<std::int64_t> integer(std::string_view key) const;

        /// Reads \a key as a double. Integer and floating-point values are accepted.
        ///
        /// \return The value, or an \c InvalidFormat error if the key is missing or holds another
        ///         type.
        srt::Expected<double> number(std::string_view key) const;

        /// Reads \a key as a UTF-8 string.
        ///
        /// \return The value, or an \c InvalidFormat error if the key is missing or holds another
        ///         type.
        srt::Expected<std::string> string(std::string_view key) const;

    private:
        struct Value {
            enum class Kind { Unsigned, Signed, Float, Bool, String, Array };

            Kind kind = Kind::Bool;
            std::uint64_t unsignedValue = 0;
            std::int64_t signedValue = 0;
            double floatValue = 0;
            bool boolValue = false;
            std::string stringValue;
        };

        static srt::Expected<Value> readValue(std::ifstream &file, std::uint32_t type, int depth);
        static srt::Expected<void> skipValue(std::ifstream &file, std::uint32_t type, int depth);

        std::map<std::string, Value> m_values;
    };

}

#endif // OTTER_GGMLUTIL_GGUFMETADATA_H
