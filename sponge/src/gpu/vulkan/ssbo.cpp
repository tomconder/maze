#include "gpu/ssbo.hpp"

#include "gpu/deletionqueue.hpp"
#include "gpu/vulkan/drawstate.hpp"
#include "gpu/vulkan/resources.hpp"

namespace sponge::gpu {

SSBO::SSBO(const std::size_t bytes, const Access access) {
    id = vulkan::createBuffer(
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, nullptr, bytes,
        access == Access::HostRead ? vulkan::HostAccess::Read :
                                     vulkan::HostAccess::Write);
}

void SSBO::read(void* out, const std::size_t bytes) const {
    vulkan::readBuffer(id, out, bytes);
}

SSBO::~SSBO() {
    destroyLater(ObjectKind::Buffer, id);
}

void SSBO::update(const void* data, const std::size_t bytes) const {
    vulkan::writeBuffer(id, data, bytes);
}

void SSBO::bindBase(const uint32_t binding) const {
    auto& storage = vulkan::drawState().storage;
    if (binding < storage.size()) {
        storage[binding] = id;
    }
}

void SSBO::unbind(const uint32_t binding) {
    auto& storage = vulkan::drawState().storage;
    if (binding < storage.size()) {
        storage[binding] = 0;
    }
}

}  // namespace sponge::gpu
