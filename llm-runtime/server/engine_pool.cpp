#include "server/engine_pool.h"
#include <cassert>
#include <stdexcept>

namespace llm_runtime {

EnginePool::EnginePool(const std::string & model_path, int count) {
    if (count <= 0 || count > 4) {
        throw std::invalid_argument("worker count must be between 1 and 4");
    }
    engines_.resize(static_cast<std::size_t>(count));
    available_.assign(static_cast<std::size_t>(count), true);
    for (auto & engine : engines_) {
        engine.load_model(model_path);
    }
}

EnginePool::Lease EnginePool::try_checkout(unsigned long long req_id) {
    std::size_t checked_out = 0;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (std::size_t i = 0; i < available_.size(); ++i) {
            if (available_[i]) {
                available_[i] = 0;
                checked_out = i;
                found = true;
                break;
            }
        }
    }
    if (found) {
        LOG_INFO("[pool] checkout index=" + std::to_string(checked_out)
                 + " req=" + std::to_string(req_id));
        return Lease(this, checked_out, req_id);
    }
    LOG_WARN("[pool] exhausted req=" + std::to_string(req_id));
    return Lease{};
}

void EnginePool::release(std::size_t index, unsigned long long req_id) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        assert(available_[index] == 0);
        available_[index] = 1;
    }
    LOG_INFO("[pool] release index=" + std::to_string(index)
             + " req=" + std::to_string(req_id));
}

EnginePool::Lease::Lease(EnginePool * pool, std::size_t index, unsigned long long req_id)
    : pool_(pool), index_(index), req_id_(req_id) {}

EnginePool::Lease::~Lease() {
    if (pool_ != nullptr) {
        pool_->release(index_, req_id_);
    }
}

EnginePool::Lease::Lease(Lease && other) noexcept
    : pool_(other.pool_), index_(other.index_), req_id_(other.req_id_) {
    other.pool_ = nullptr;
}

EnginePool::Lease & EnginePool::Lease::operator=(Lease && other) noexcept {
    if (this != &other) {
        if (pool_ != nullptr) {
            pool_->release(index_, req_id_);
        }
        pool_  = other.pool_;
        index_ = other.index_;
        req_id_ = other.req_id_;
        other.pool_ = nullptr;
    }
    return *this;
}

InferenceEngine & EnginePool::Lease::engine() {
    if (pool_ == nullptr) {
        throw std::logic_error("no engine leased");
    }
    return pool_->engines_[index_];
}

} // namespace llm_runtime
