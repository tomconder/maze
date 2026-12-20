#pragma once

#include "logging/log.hpp"

#include <mutex>
#include <utility>
#include <vector>

namespace sponge::logging {

// Every log line since startup, for the debug UI to list. Any thread can log,
// so both calls lock.
class MessageBuffer final {
public:
    static MessageBuffer& get() {
        static MessageBuffer buffer;
        return buffer;
    }

    void add(LogItem item) {
        std::scoped_lock lock(mutex);
        messages.emplace_back(std::move(item));
    }

    // fn runs under the lock and must not log.
    template <typename Fn>
    void forEach(Fn&& fn) const {
        std::scoped_lock lock(mutex);
        for (const auto& item : messages) {
            fn(item);
        }
    }

private:
    MessageBuffer() = default;

    mutable std::mutex   mutex;
    std::vector<LogItem> messages;
};

}  // namespace sponge::logging
