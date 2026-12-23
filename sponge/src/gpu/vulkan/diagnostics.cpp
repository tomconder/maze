#include "gpu/debug/diagnostics.hpp"

#include "gpu/vulkan/vulkan.hpp"
#include "logging/log.hpp"

namespace sponge::gpu::debug {

void Diagnostics::log() {
    [[maybe_unused]] const VkPhysicalDeviceProperties& properties =
        vulkan::state().device.physical_device.properties;

    SPONGE_GPU_INFO("Detected Vulkan version {}.{}.{}",
                    VK_API_VERSION_MAJOR(properties.apiVersion),
                    VK_API_VERSION_MINOR(properties.apiVersion),
                    VK_API_VERSION_PATCH(properties.apiVersion));
    SPONGE_GPU_INFO("Vulkan graphics engine:");
    SPONGE_GPU_INFO("  {:12} {:#06x}", "Vendor:", properties.vendorID);
    SPONGE_GPU_INFO("  {:12} {}", "Device:", properties.deviceName);
    SPONGE_GPU_INFO("  {:12} {:#x}", "Driver:", properties.driverVersion);
}

}  // namespace sponge::gpu::debug
