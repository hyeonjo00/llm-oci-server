#pragma once
#include "core/inference_engine.h"
#include "server/logger.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace llm_runtime {

class EnginePool {
public:
    EnginePool(const std::string & model_path, int count);

    ~EnginePool() = default;
    EnginePool(const EnginePool &) = delete;
    EnginePool & operator=(const EnginePool &) = delete;

    class Lease {
    public:
        Lease() = default;
        ~Lease();
        Lease(const Lease &) = delete;
        Lease & operator=(const Lease &) = delete;
        Lease(Lease &&) noexcept;
        Lease & operator=(Lease &&) noexcept;

        bool valid() const { return pool_ != nullptr; }
        InferenceEngine & engine();

    private:
        friend class EnginePool;
        Lease(EnginePool * pool, std::size_t index, unsigned long long req_id);
        EnginePool * pool_ = nullptr;
        std::size_t index_ = 0;
        unsigned long long req_id_ = 0;
    };

    // req_id=0 means no request id is available.
    Lease try_checkout(unsigned long long req_id = 0);

private:
    void release(std::size_t index, unsigned long long req_id);

    std::vector<InferenceEngine> engines_;
    std::vector<std::uint8_t> available_;
    std::mutex mutex_;
};

} // namespace llm_runtime
