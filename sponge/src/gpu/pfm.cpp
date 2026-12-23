#include "gpu/readback.hpp"

#include <fstream>

namespace sponge::gpu {

bool writePfm(const Image& image, const char* path) {
    std::ofstream file(path, std::ios::binary);
    // Negative scale marks little endian.
    file << "PF\n" << image.width << ' ' << image.height << "\n-1.0\n";
    file.write(reinterpret_cast<const char*>(image.rgb.data()),
               static_cast<std::streamsize>(image.rgb.size() * sizeof(float)));
    return file.good();
}

}  // namespace sponge::gpu
