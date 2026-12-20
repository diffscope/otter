#ifndef OTTER_TESTS_UTIL_GGMLUTIL_GGUFTESTWRITER_H
#define OTTER_TESTS_UTIL_GGMLUTIL_GGUFTESTWRITER_H

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

namespace otter::test {

    /// Writes a minimal GGUF file carrying metadata only, for the tests that need a model whose
    /// metadata the provider can read. The file has no tensors, which is enough because the
    /// provider reads only the metadata block.
    class GgufTestFile {
    public:
        void setString(const std::string &key, const std::string &value) {
            std::string payload;
            appendString(payload, value);
            add(key, 8, std::move(payload));
        }

        void setInt32(const std::string &key, std::int32_t value) {
            std::string payload;
            appendLittle(payload, static_cast<std::uint32_t>(value), 4);
            add(key, 5, std::move(payload));
        }

        void setFloat32(const std::string &key, float value) {
            std::uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            std::string payload;
            appendLittle(payload, bits, 4);
            add(key, 6, std::move(payload));
        }

        void setBool(const std::string &key, bool value) {
            std::string payload(1, static_cast<char>(value ? 1 : 0));
            add(key, 7, std::move(payload));
        }

        void setStringArray(const std::string &key, const std::vector<std::string> &values) {
            std::string payload;
            appendLittle(payload, 8, 4);
            appendLittle(payload, values.size(), 8);
            for (const auto &value : values) {
                appendString(payload, value);
            }
            add(key, 9, std::move(payload));
        }

        bool write(const std::filesystem::path &path, std::uint32_t version = 3) const {
            std::string bytes;
            bytes.append("GGUF", 4);
            appendLittle(bytes, version, 4);
            appendLittle(bytes, 0, 8);
            appendLittle(bytes, m_entries.size(), 8);
            for (const auto &entry : m_entries) {
                appendString(bytes, entry.key);
                appendLittle(bytes, entry.type, 4);
                bytes += entry.payload;
            }
            std::ofstream file(path, std::ios::binary);
            if (!file.is_open()) {
                return false;
            }
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            file.close();
            return static_cast<bool>(file);
        }

    private:
        struct Entry {
            std::string key;
            std::uint32_t type;
            std::string payload;
        };

        static void appendLittle(std::string &out, std::uint64_t value, std::size_t size) {
            for (std::size_t index = 0; index < size; ++index) {
                out.push_back(static_cast<char>((value >> (8 * index)) & 0xff));
            }
        }

        static void appendString(std::string &out, const std::string &text) {
            appendLittle(out, text.size(), 8);
            out += text;
        }

        void add(const std::string &key, std::uint32_t type, std::string payload) {
            m_entries.push_back({key, type, std::move(payload)});
        }

        std::vector<Entry> m_entries;
    };

}

#endif // OTTER_TESTS_UTIL_GGMLUTIL_GGUFTESTWRITER_H
