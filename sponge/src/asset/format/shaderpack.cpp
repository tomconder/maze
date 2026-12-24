#include "asset/format/shaderpack.hpp"

#include <fmt/format.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>

namespace sponge::asset::shaderpack {

namespace {

constexpr std::array<char, 4> magic{ 'S', 'P', 'S', 'H' };
constexpr size_t              wordSize = sizeof(uint32_t);

// A cursor over the file. A read past the end fails and stays failed.
class Reader {
public:
    explicit Reader(const std::span<const uint8_t> bytes) : bytes(bytes) {}

    bool ok() const {
        return !failed;
    }

    bool atEnd() const {
        return pos == bytes.size();
    }

    uint32_t u32() {
        uint32_t value = 0;
        if (const auto field = take(wordSize); !field.empty()) {
            std::memcpy(&value, field.data(), wordSize);
        }
        return value;
    }

    // The next `size` bytes, or none after a failure.
    std::span<const uint8_t> take(const size_t size) {
        if (failed || size > bytes.size() - pos) {
            failed = true;
            return {};
        }
        const auto field = bytes.subspan(pos, size);
        pos += size;
        return field;
    }

    std::span<const uint8_t> field() {
        return take(u32());
    }

private:
    std::span<const uint8_t> bytes;
    size_t                   pos    = 0;
    bool                     failed = false;
};

}  // namespace

Sources read(const std::span<const uint8_t> bytes, const std::string& path,
             std::string& error) {
    Reader reader(bytes);

    const auto head = reader.take(magic.size());
    if (!reader.ok() || std::memcmp(head.data(), magic.data(), magic.size())) {
        error = fmt::format("Not a shader pack: {}", path);
        return {};
    }
    if (const auto found = reader.u32(); found != version) {
        error = fmt::format("Shader pack {} has version {}, expected {}", path,
                            found, version);
        return {};
    }

    Sources    sources;
    const auto count = reader.u32();
    for (uint32_t i = 0; i < count && reader.ok(); i++) {
        const auto name = reader.field();
        const auto glsl = reader.field();
        const auto code = reader.field();
        if (!reader.ok() || code.size() % wordSize != 0) {
            break;
        }

        Stage stage;
        stage.glsl.assign(reinterpret_cast<const char*>(glsl.data()),
                          glsl.size());
        stage.spirv.resize(code.size() / wordSize);
        std::memcpy(stage.spirv.data(), code.data(), code.size());
        sources.emplace(std::string{ reinterpret_cast<const char*>(name.data()),
                                     name.size() },
                        std::move(stage));
    }
    if (!reader.ok() || !reader.atEnd() || sources.size() != count) {
        error = fmt::format("Shader pack is truncated or damaged: {}", path);
        return {};
    }
    return sources;
}

}  // namespace sponge::asset::shaderpack
