#pragma once
#include "server/engine_pool.h"
#include <memory>
#include <string>

namespace llm_runtime {

class SseServer {
public:
    explicit SseServer(EnginePool & pool);
    ~SseServer();

    SseServer(const SseServer &) = delete;
    SseServer & operator=(const SseServer &) = delete;

    void listen(const std::string & host, int port);
    void stop();

private:
    EnginePool & pool_;
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace llm_runtime
