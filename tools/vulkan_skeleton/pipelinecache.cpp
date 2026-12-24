#include "pipelinecache.hpp"

#include <spdlog/spdlog.h>

#include <fstream>
#include <iterator>
#include <vector>

namespace skeleton {

namespace {

std::vector<char> readFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return {};
    }
    return { std::istreambuf_iterator<char>(file),
             std::istreambuf_iterator<char>() };
}

size_t cacheSize(VkDevice device, VkPipelineCache cache) {
    size_t size = 0;
    vkGetPipelineCacheData(device, cache, &size, nullptr);
    return size;
}

}  // namespace

PipelineCache::PipelineCache(VkDevice device, std::filesystem::path path) :
    device_(device), path_(std::move(path)) {
    const std::vector<char> data =
        path_.empty() ? std::vector<char>{} : readFile(path_);

    VkPipelineCacheCreateInfo info{
        VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO
    };
    info.initialDataSize = data.size();
    info.pInitialData    = data.data();
    vkCreatePipelineCache(device, &info, nullptr, &cache_);

    if (data.empty()) {
        spdlog::info("Pipeline cache: starts empty");
        return;
    }
    // A driver that drops the data gives back a cache with only its header.
    const size_t kept = cacheSize(device, cache_);
    spdlog::info("Pipeline cache: {} bytes in the file, {}", data.size(),
                 kept == data.size() ? "accepted by the driver" :
                                       "dropped by the driver");
}

PipelineCache::~PipelineCache() {
    if (!path_.empty()) {
        size_t            size = cacheSize(device_, cache_);
        std::vector<char> data(size);
        vkGetPipelineCacheData(device_, cache_, &size, data.data());
        std::ofstream file(path_, std::ios::binary | std::ios::trunc);
        file.write(data.data(), static_cast<std::streamsize>(size));
        spdlog::info("Pipeline cache: saved {} bytes", size);
    }
    vkDestroyPipelineCache(device_, cache_, nullptr);
}

}  // namespace skeleton
