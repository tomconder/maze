#include "uploadcheck.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <numeric>
#include <vector>

namespace skeleton {

namespace {

// Larger than the first staging buffer, so the staging buffer must grow.
constexpr size_t   bufferBytes = 3U << 20;
constexpr uint32_t imageSide   = 64;
constexpr size_t   texelBytes  = 4;

std::vector<std::byte> pattern(size_t size) {
    std::vector<std::byte> data(size);
    for (size_t i = 0; i < size; i++) {
        data[i] = static_cast<std::byte>((i * 31 + i / 251) & 0xFF);
    }
    return data;
}

bool checkBuffer(GpuMemory& memory) {
    const std::vector<std::byte> data = pattern(bufferBytes);
    Buffer buffer = memory.createBuffer(data.size(),
                                        VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                        MemoryKind::DeviceLocal);
    memory.upload(buffer, data);

    std::vector<std::byte> back(data.size());
    memory.download(buffer, back);
    memory.destroy(buffer);
    return back == data;
}

bool checkImage(GpuMemory& memory) {
    const std::vector<std::byte> data =
        pattern(static_cast<size_t>(imageSide) * imageSide * texelBytes);
    Image image =
        memory.createImage({ imageSide, imageSide }, VK_FORMAT_R8G8B8A8_UNORM);
    memory.upload(image, data);

    std::vector<std::byte> back(data.size());
    memory.download(image, back);
    memory.destroy(image);
    return back == data;
}

}  // namespace

bool checkUploads(GpuMemory& memory) {
    const bool bufferOk = checkBuffer(memory);
    const bool imageOk  = checkImage(memory);
    spdlog::info("Upload check: buffer {}, image {}",
                 bufferOk ? "ok" : "DIFFERS", imageOk ? "ok" : "DIFFERS");
    return bufferOk && imageOk;
}

}  // namespace skeleton
