#pragma once

#include "logging/log.hpp"
#include "logging/messagebuffer.hpp"

#include <spdlog/sinks/base_sink.h>

namespace sponge::logging {

// Copies each formatted log line into the MessageBuffer.
template <typename Mutex>
class MessageSink final : public spdlog::sinks::base_sink<Mutex> {
protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        spdlog::memory_buf_t formatted;
        spdlog::sinks::base_sink<Mutex>::formatter_->format(msg, formatted);

        MessageBuffer::get().add({
            .message    = fmt::to_string(formatted),
            .loggerName = msg.logger_name.data(),
            .level      = static_cast<Level>(msg.level),
        });
    }

    void flush_() override {}
};

}  // namespace sponge::logging
