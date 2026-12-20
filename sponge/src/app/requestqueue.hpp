#pragma once

#include <functional>
#include <mutex>
#include <utility>
#include <vector>

namespace sponge::app {

// Calls that must run on one thread, posted from any thread. The owning thread
// drains the queue once a frame and runs the calls in the order they were
// posted.
class RequestQueue final {
public:
    void post(std::function<void()> request) {
        std::scoped_lock lock(mutex);
        pending.emplace_back(std::move(request));
    }

    void drain() {
        {
            std::scoped_lock lock(mutex);
            running.swap(pending);
        }
        for (const auto& request : running) {
            request();
        }
        running.clear();
    }

private:
    std::mutex                         mutex;
    std::vector<std::function<void()>> pending;
    // Owning thread only. A member, so that both vectors keep their storage.
    std::vector<std::function<void()>> running;
};

}  // namespace sponge::app
