#include "ggml-backend.h"
#include "llama.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
#include <vector>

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

namespace {

constexpr int kContextTokens = 2048;

void set_error(char * buffer, std::size_t size, const std::string & message) {
    if (buffer == nullptr || size == 0) {
        return;
    }

    const std::size_t n = std::min(size - 1, message.size());
    std::memcpy(buffer, message.data(), n);
    buffer[n] = '\0';
}

struct LlamaBackend {
    LlamaBackend() {
        ggml_backend_load_all();
    }

    ~LlamaBackend() {
        llama_backend_free();
    }
};

void ensure_backend() {
    static LlamaBackend backend;
    (void) backend;
}

std::string token_to_piece(const llama_vocab * vocab, llama_token token) {
    char stack_buffer[256];
    const int stack_size = llama_token_to_piece(
        vocab,
        token,
        stack_buffer,
        sizeof(stack_buffer),
        0,
        true);

    if (stack_size >= 0) {
        return std::string(stack_buffer, static_cast<std::size_t>(stack_size));
    }

    std::vector<char> heap_buffer(static_cast<std::size_t>(-stack_size));
    const int heap_size = llama_token_to_piece(
        vocab,
        token,
        heap_buffer.data(),
        heap_buffer.size(),
        0,
        true);

    if (heap_size < 0) {
        return {};
    }

    return std::string(heap_buffer.data(), static_cast<std::size_t>(heap_size));
}

} // namespace

struct LlmRuntimeLlamaHandle {
    ~LlmRuntimeLlamaHandle() {
        if (sampler != nullptr) {
            llama_sampler_free(sampler);
        }
        if (context != nullptr) {
            llama_free(context);
        }
        if (model != nullptr) {
            llama_model_free(model);
        }
    }

    llama_model * model = nullptr;
    llama_context * context = nullptr;
    llama_sampler * sampler = nullptr;
    const llama_vocab * vocab = nullptr;
};

extern "C" LlmRuntimeLlamaHandle * llmr_llama_create() {
    ensure_backend();
    return new LlmRuntimeLlamaHandle();
}

extern "C" void llmr_llama_destroy(LlmRuntimeLlamaHandle * handle) {
    delete handle;
}

extern "C" bool llmr_llama_load_model(
    LlmRuntimeLlamaHandle * handle,
    const char * path,
    char * error,
    std::size_t error_size) {
    if (handle == nullptr) {
        set_error(error, error_size, "invalid llama runtime handle");
        return false;
    }
    if (path == nullptr || path[0] == '\0') {
        set_error(error, error_size, "model path is empty");
        return false;
    }

    if (handle->sampler != nullptr) {
        llama_sampler_free(handle->sampler);
        handle->sampler = nullptr;
    }
    if (handle->context != nullptr) {
        llama_free(handle->context);
        handle->context = nullptr;
    }
    if (handle->model != nullptr) {
        llama_model_free(handle->model);
        handle->model = nullptr;
    }

    llama_model_params model_params = llama_model_default_params();
    handle->model = llama_model_load_from_file(path, model_params);
    if (handle->model == nullptr) {
        set_error(error, error_size, "unable to load model");
        return false;
    }

    handle->vocab = llama_model_get_vocab(handle->model);

    llama_context_params context_params = llama_context_default_params();
    context_params.n_ctx = kContextTokens;
    context_params.n_batch = kContextTokens;
    context_params.no_perf = true;

    handle->context = llama_init_from_model(handle->model, context_params);
    if (handle->context == nullptr) {
        set_error(error, error_size, "failed to create llama context");
        return false;
    }

    llama_sampler_chain_params sampler_params = llama_sampler_chain_default_params();
    sampler_params.no_perf = true;

    handle->sampler = llama_sampler_chain_init(sampler_params);
    if (handle->sampler == nullptr) {
        set_error(error, error_size, "failed to create llama sampler");
        return false;
    }

    llama_sampler_chain_add(handle->sampler, llama_sampler_init_greedy());
    return true;
}

extern "C" bool llmr_llama_generate(
    LlmRuntimeLlamaHandle * handle,
    const char * prompt,
    int max_new_tokens,
    LlmRuntimeTokenCallback callback,
    void * user,
    char * error,
    std::size_t error_size) {
    if (handle == nullptr || handle->model == nullptr || handle->context == nullptr || handle->sampler == nullptr) {
        set_error(error, error_size, "model is not loaded");
        return false;
    }
    if (prompt == nullptr || prompt[0] == '\0') {
        set_error(error, error_size, "prompt is empty");
        return false;
    }
    if (max_new_tokens <= 0) {
        set_error(error, error_size, "max_new_tokens must be positive");
        return false;
    }

    llama_memory_clear(llama_get_memory(handle->context), true);
    llama_sampler_reset(handle->sampler);

    const int n_prompt = -llama_tokenize(
        handle->vocab,
        prompt,
        std::strlen(prompt),
        nullptr,
        0,
        true,
        true);

    if (n_prompt <= 0) {
        set_error(error, error_size, "failed to tokenize prompt");
        return false;
    }

    if (n_prompt + max_new_tokens > kContextTokens) {
        set_error(error, error_size, "prompt and generation exceed context window");
        return false;
    }

    std::vector<llama_token> prompt_tokens(static_cast<std::size_t>(n_prompt));
    const int tokenized = llama_tokenize(
        handle->vocab,
        prompt,
        std::strlen(prompt),
        prompt_tokens.data(),
        prompt_tokens.size(),
        true,
        true);

    if (tokenized < 0) {
        set_error(error, error_size, "failed to tokenize prompt");
        return false;
    }

    llama_batch batch = llama_batch_get_one(prompt_tokens.data(), prompt_tokens.size());
    if (llama_decode(handle->context, batch) != 0) {
        set_error(error, error_size, "failed to evaluate prompt");
        return false;
    }

    for (int i = 0; i < max_new_tokens; ++i) {
        llama_token token = llama_sampler_sample(handle->sampler, handle->context, -1);
        llama_sampler_accept(handle->sampler, token);

        if (llama_vocab_is_eog(handle->vocab, token)) {
            break;
        }

        const std::string piece = token_to_piece(handle->vocab, token);
        if (!piece.empty() && callback != nullptr) {
            if (!callback(piece.data(), piece.size(), user)) {
                return true;
            }
        }

        batch = llama_batch_get_one(&token, 1);
        if (llama_decode(handle->context, batch) != 0) {
            set_error(error, error_size, "failed to evaluate generated token");
            return false;
        }
    }

    return true;
}
