#include "GgufMetadata.h"

#include <cstring>
#include <fstream>
#include <limits>
#include <system_error>
#include <utility>

#include <stdcorelib/path.h>

#include <synthrt/Support/Error.h>

namespace otter::ggml {

    namespace {

        constexpr std::uint32_t GGUF_MINIMUM_VERSION = 2;
        constexpr int MAXIMUM_ARRAY_DEPTH = 32;
        constexpr std::uint64_t MAXIMUM_STRING_LENGTH = 64 * 1024 * 1024;
        constexpr std::uint64_t MAXIMUM_ARRAY_ELEMENTS = 16 * 1024 * 1024;

        // The value types of the GGUF metadata, as the format specification numbers them.
        enum GgufValueType : std::uint32_t {
            UINT8 = 0,
            INT8 = 1,
            UINT16 = 2,
            INT16 = 3,
            UINT32 = 4,
            INT32 = 5,
            FLOAT32 = 6,
            BOOL = 7,
            STRING = 8,
            ARRAY = 9,
            UINT64 = 10,
            INT64 = 11,
            FLOAT64 = 12,
        };

        srt::Error truncatedError() {
            return srt::Error(srt::Error::InvalidFormat, "the GGUF metadata ends inside a field");
        }

        bool readExact(std::ifstream &file, void *destination, std::size_t size) {
            if (size == 0) {
                return true;
            }
            file.read(static_cast<char *>(destination), static_cast<std::streamsize>(size));
            return static_cast<std::size_t>(file.gcount()) == size;
        }

        bool readUnsigned(std::ifstream &file, std::size_t size, std::uint64_t &out) {
            unsigned char bytes[8] = {};
            if (size == 0 || size > sizeof(bytes) || !readExact(file, bytes, size)) {
                return false;
            }
            out = 0;
            for (std::size_t i = 0; i < size; ++i) {
                out |= static_cast<std::uint64_t>(bytes[i]) << (8 * i);
            }
            return true;
        }

        bool readFloat32(std::ifstream &file, double &out) {
            std::uint64_t raw = 0;
            if (!readUnsigned(file, 4, raw)) {
                return false;
            }
            const std::uint32_t bits = static_cast<std::uint32_t>(raw);
            float value = 0;
            std::memcpy(&value, &bits, sizeof(value));
            out = static_cast<double>(value);
            return true;
        }

        bool readFloat64(std::ifstream &file, double &out) {
            std::uint64_t bits = 0;
            if (!readUnsigned(file, 8, bits)) {
                return false;
            }
            double value = 0;
            std::memcpy(&value, &bits, sizeof(value));
            out = value;
            return true;
        }

        srt::Expected<std::string> readString(std::ifstream &file) {
            std::uint64_t length = 0;
            if (!readUnsigned(file, 8, length)) {
                return truncatedError();
            }
            if (length > MAXIMUM_STRING_LENGTH) {
                return srt::Error(srt::Error::InvalidFormat,
                                  "a GGUF metadata string is longer than the reader accepts");
            }
            std::string text(static_cast<std::size_t>(length), '\0');
            if (length != 0 && !readExact(file, text.data(), text.size())) {
                return truncatedError();
            }
            return text;
        }

    }

    srt::Expected<GgufMetadata::Value> GgufMetadata::readValue(std::ifstream &file,
                                                               std::uint32_t type, int depth) {
        Value value;
        std::uint64_t raw = 0;
        switch (type) {
            case UINT8:
            case UINT16:
            case UINT32:
            case UINT64: {
                const std::size_t size = type == UINT8    ? 1
                                         : type == UINT16 ? 2
                                         : type == UINT32 ? 4
                                                          : 8;
                if (!readUnsigned(file, size, raw)) {
                    return truncatedError();
                }
                value.kind = Value::Kind::Unsigned;
                value.unsignedValue = raw;
                return value;
            }
            case INT8:
            case INT16:
            case INT32:
            case INT64: {
                const std::size_t size = type == INT8    ? 1
                                         : type == INT16 ? 2
                                         : type == INT32 ? 4
                                                         : 8;
                if (!readUnsigned(file, size, raw)) {
                    return truncatedError();
                }
                std::int64_t signedValue = 0;
                if (size == 1) {
                    signedValue = static_cast<std::int8_t>(static_cast<std::uint8_t>(raw));
                } else if (size == 2) {
                    signedValue = static_cast<std::int16_t>(static_cast<std::uint16_t>(raw));
                } else if (size == 4) {
                    signedValue = static_cast<std::int32_t>(static_cast<std::uint32_t>(raw));
                } else {
                    signedValue = static_cast<std::int64_t>(raw);
                }
                value.kind = Value::Kind::Signed;
                value.signedValue = signedValue;
                return value;
            }
            case FLOAT32: {
                double number = 0;
                if (!readFloat32(file, number)) {
                    return truncatedError();
                }
                value.kind = Value::Kind::Float;
                value.floatValue = number;
                return value;
            }
            case FLOAT64: {
                double number = 0;
                if (!readFloat64(file, number)) {
                    return truncatedError();
                }
                value.kind = Value::Kind::Float;
                value.floatValue = number;
                return value;
            }
            case BOOL: {
                if (!readUnsigned(file, 1, raw)) {
                    return truncatedError();
                }
                if (raw > 1) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "a GGUF metadata boolean is neither zero nor one");
                }
                value.kind = Value::Kind::Bool;
                value.boolValue = raw != 0;
                return value;
            }
            case STRING: {
                auto text = readString(file);
                if (!text) {
                    return text.takeError();
                }
                value.kind = Value::Kind::String;
                value.stringValue = text.take();
                return value;
            }
            case ARRAY: {
                auto skipped = skipValue(file, type, depth);
                if (!skipped) {
                    return skipped.takeError();
                }
                value.kind = Value::Kind::Array;
                return value;
            }
            default:
                return srt::Error(srt::Error::InvalidFormat,
                                  "the GGUF metadata has the unknown value type " +
                                      std::to_string(type));
        }
    }

    srt::Expected<void> GgufMetadata::skipValue(std::ifstream &file, std::uint32_t type,
                                                int depth) {
        if (depth > MAXIMUM_ARRAY_DEPTH) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the GGUF metadata nests arrays more deeply than the reader accepts");
        }
        switch (type) {
            case UINT8:
            case INT8:
            case BOOL: {
                unsigned char byte = 0;
                if (!readExact(file, &byte, 1)) {
                    return truncatedError();
                }
                if (type == BOOL && byte > 1) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "a GGUF metadata boolean is neither zero nor one");
                }
                return srt::Expected<void>();
            }
            case UINT16:
            case INT16: {
                unsigned char bytes[2] = {};
                if (!readExact(file, bytes, sizeof(bytes))) {
                    return truncatedError();
                }
                return srt::Expected<void>();
            }
            case UINT32:
            case INT32:
            case FLOAT32: {
                unsigned char bytes[4] = {};
                if (!readExact(file, bytes, sizeof(bytes))) {
                    return truncatedError();
                }
                return srt::Expected<void>();
            }
            case UINT64:
            case INT64:
            case FLOAT64: {
                unsigned char bytes[8] = {};
                if (!readExact(file, bytes, sizeof(bytes))) {
                    return truncatedError();
                }
                return srt::Expected<void>();
            }
            case STRING: {
                auto text = readString(file);
                if (!text) {
                    return text.takeError();
                }
                return srt::Expected<void>();
            }
            case ARRAY: {
                std::uint64_t elementType = 0;
                std::uint64_t count = 0;
                if (!readUnsigned(file, 4, elementType) || !readUnsigned(file, 8, count)) {
                    return truncatedError();
                }
                if (count > MAXIMUM_ARRAY_ELEMENTS) {
                    return srt::Error(srt::Error::InvalidFormat,
                                      "a GGUF metadata array is longer than the reader accepts");
                }
                for (std::uint64_t index = 0; index < count; ++index) {
                    auto skipped =
                        skipValue(file, static_cast<std::uint32_t>(elementType), depth + 1);
                    if (!skipped) {
                        return skipped;
                    }
                }
                return srt::Expected<void>();
            }
            default:
                return srt::Error(srt::Error::InvalidFormat,
                                  "the GGUF metadata has the unknown value type " +
                                      std::to_string(type));
        }
    }

    srt::Expected<GgufMetadata> GgufMetadata::read(const std::filesystem::path &path) {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open()) {
            return srt::Error(srt::Error::FileNotOpen,
                              "cannot open the GGUF file " + stdc::path::to_utf8(path));
        }
        char magic[4] = {};
        if (!readExact(file, magic, sizeof(magic)) || std::memcmp(magic, "GGUF", 4) != 0) {
            return srt::Error(srt::Error::InvalidFormat,
                              "not a GGUF file: " + stdc::path::to_utf8(path));
        }
        std::uint64_t version = 0;
        std::uint64_t tensorCount = 0;
        std::uint64_t kvCount = 0;
        if (!readUnsigned(file, 4, version)) {
            return truncatedError();
        }
        if (version < GGUF_MINIMUM_VERSION) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the GGUF file " + stdc::path::to_utf8(path) + " has version " +
                                  std::to_string(version) + ", which predates the metadata format");
        }
        if (!readUnsigned(file, 8, tensorCount) || !readUnsigned(file, 8, kvCount)) {
            return truncatedError();
        }
        // The tensor count describes what follows the metadata. The metadata block is read from
        // here on and the tensors are never touched.
        (void) tensorCount;
        GgufMetadata metadata;
        for (std::uint64_t index = 0; index < kvCount; ++index) {
            auto key = readString(file);
            if (!key) {
                return key.takeError();
            }
            std::uint64_t type = 0;
            if (!readUnsigned(file, 4, type)) {
                return truncatedError();
            }
            auto value = readValue(file, static_cast<std::uint32_t>(type), 0);
            if (!value) {
                return value.takeError();
            }
            metadata.m_values.insert_or_assign(std::move(key.take()), value.take());
        }
        return metadata;
    }

    bool GgufMetadata::contains(std::string_view key) const {
        return m_values.find(std::string(key)) != m_values.end();
    }

    srt::Expected<std::int64_t> GgufMetadata::integer(std::string_view key) const {
        const auto it = m_values.find(std::string(key));
        if (it == m_values.end()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the GGUF metadata has no " + std::string(key));
        }
        const auto &value = it->second;
        if (value.kind == Value::Kind::Unsigned) {
            if (value.unsignedValue >
                static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
                return srt::Error(srt::Error::InvalidFormat, "the GGUF metadata value " +
                                                                 std::string(key) +
                                                                 " is out of the integer range");
            }
            return static_cast<std::int64_t>(value.unsignedValue);
        }
        if (value.kind == Value::Kind::Signed) {
            return value.signedValue;
        }
        return srt::Error(srt::Error::InvalidFormat,
                          "the GGUF metadata value " + std::string(key) + " is not an integer");
    }

    srt::Expected<double> GgufMetadata::number(std::string_view key) const {
        const auto it = m_values.find(std::string(key));
        if (it == m_values.end()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the GGUF metadata has no " + std::string(key));
        }
        const auto &value = it->second;
        if (value.kind == Value::Kind::Float) {
            return value.floatValue;
        }
        if (value.kind == Value::Kind::Unsigned) {
            return static_cast<double>(value.unsignedValue);
        }
        if (value.kind == Value::Kind::Signed) {
            return static_cast<double>(value.signedValue);
        }
        return srt::Error(srt::Error::InvalidFormat,
                          "the GGUF metadata value " + std::string(key) + " is not a number");
    }

    srt::Expected<std::string> GgufMetadata::string(std::string_view key) const {
        const auto it = m_values.find(std::string(key));
        if (it == m_values.end()) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the GGUF metadata has no " + std::string(key));
        }
        if (it->second.kind != Value::Kind::String) {
            return srt::Error(srt::Error::InvalidFormat,
                              "the GGUF metadata value " + std::string(key) + " is not a string");
        }
        return it->second.stringValue;
    }

}
