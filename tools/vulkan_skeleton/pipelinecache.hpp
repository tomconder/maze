#pragma once

#include <vulkan/vulkan.h>

#include <filesystem>

namespace skeleton {

// A VkPipelineCache that starts from a file and writes itself back to the file
// when it is destroyed. The driver checks the data against its own version, so
// a file from another driver or driver version is dropped and the run goes on
// with an empty cache. With an empty path the cache lives in memory only.
// Destroy it before the device.
class PipelineCache {
public:
    PipelineCache(VkDevice device, std::filesystem::path path);
    ~PipelineCache();
    PipelineCache(const PipelineCache&)            = delete;
    PipelineCache& operator=(const PipelineCache&) = delete;

    [[nodiscard]] VkPipelineCache handle() const {
        return cache_;
    }

private:
    VkDevice              device_;
    std::filesystem::path path_;
    VkPipelineCache       cache_ = VK_NULL_HANDLE;
};

}  // namespace skeleton
