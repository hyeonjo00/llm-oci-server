#pragma once

#include <functional>
#include <memory>
#include <string>

namespace llm_runtime {

class InferenceEngine {
public:
    InferenceEngine();
    ~InferenceEngine();

    InferenceEngine(const InferenceEngine &) = delete;
    InferenceEngine & operator=(const InferenceEngine &) = delete;

    InferenceEngine(InferenceEngine &&) noexcept;
    InferenceEngine & operator=(InferenceEngine &&) noexcept;

    void load_model(const std::string & path);
    void generate_stream(
        const std::string & prompt,
        int max_tokens,
        std::function<bool(std::string)> on_token);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace llm_runtime
