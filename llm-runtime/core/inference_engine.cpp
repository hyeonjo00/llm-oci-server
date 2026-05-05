#include "inference_engine.h"

#include <cstddef>
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>

extern "C" {
struct LlmRuntimeLlamaHandle;

using LlmRuntimeTokenCallback = bool (*)(const char * text, std::size_t size, void * user);

LlmRuntimeLlamaHandle * llmr_llama_create();
void llmr_llama_destroy(LlmRuntimeLlamaHandle * handle);
bool llmr_llama_load_model(
    LlmRuntimeLlamaHandle * handle,
    const char * path,
    char * error,
    std::size_t error_size);
bool llmr_llama_generate(
    LlmRuntimeLlamaHandle * handle,
    const char * prompt,
    int max_new_tokens,
    LlmRuntimeTokenCallback callback,
    void * user,
    char * error,
    std::size_t error_size);
}

namespace llm_runtime {
namespace {

constexpr std::size_t kErrorBufferSize = 1024;

bool invoke_token_callback(const char * text, std::size_t size, void * user) {
    auto * fn = static_cast<std::function<bool(std::string)> *>(user);
    const std::string_view sv(text, size);
    return (*fn)(std::string(sv));
}

std::string checked_error(const char * fallback, const char * error) {
    if (error != nullptr && error[0] != '\0') {
        return error;
    }
    return fallback;
}

} // namespace

struct InferenceEngine::Impl {
    Impl() : handle(llmr_llama_create()) {
        if (handle == nullptr) {
            throw std::runtime_error("failed to initialize llama runtime");
        }
    }

    ~Impl() {
        llmr_llama_destroy(handle);
    }

    LlmRuntimeLlamaHandle * handle = nullptr;
};

InferenceEngine::InferenceEngine() : impl_(std::make_unique<Impl>()) {}

InferenceEngine::~InferenceEngine() = default;

InferenceEngine::InferenceEngine(InferenceEngine &&) noexcept = default;

InferenceEngine & InferenceEngine::operator=(InferenceEngine &&) noexcept = default;

void InferenceEngine::load_model(const std::string & path) {
    char error[kErrorBufferSize] = {};
    if (!llmr_llama_load_model(impl_->handle, path.c_str(), error, sizeof(error))) {
        throw std::runtime_error(checked_error("failed to load model", error));
    }
}

void InferenceEngine::generate_stream(
    const std::string & prompt,
    int max_tokens,
    std::function<bool(std::string)> on_token) {
    if (max_tokens <= 0) {
        throw std::invalid_argument("max_tokens must be > 0");
    }

    char error[kErrorBufferSize] = {};

    if (!llmr_llama_generate(
            impl_->handle,
            prompt.c_str(),
            max_tokens,
            invoke_token_callback,
            &on_token,
            error,
            sizeof(error))) {
        throw std::runtime_error(checked_error("failed to generate text", error));
    }
}

} // namespace llm_runtime
