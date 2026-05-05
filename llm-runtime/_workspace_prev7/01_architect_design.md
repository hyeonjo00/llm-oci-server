# STEP 3.5 Design: Cancellable Streaming via bool Callback

## Problem

Three related bugs in the current HTTP/SSE implementation:

1. `sink.write()` return value is ignored — if the client disconnects, writes silently fail but generation continues
2. No way to signal cancellation from the server layer down to the C generation loop
3. The `inference_mutex` stays locked for the full generation duration, blocking all other requests even when the client is long gone

## Solution: Thread-safe bool callback chain

Change the callback signature at every layer from `void` to `bool`. A `false` return means "stop generating". This threads cancellation intent from the SSE sink all the way down to the inner token loop.

### Layer-by-layer changes

**`bindings/llama_wrapper.cpp`**
- `LlmRuntimeTokenCallback`: `void (*)(...)` → `bool (*)(const char*, size_t, void*)`
- Generation loop: if `callback(...)` returns `false`, break immediately and return `true` (clean stop, not an error)

**`core/inference_engine.h`** (public API)
- `generate_stream` callback: `std::function<void(std::string)>` → `std::function<bool(std::string)>`

**`core/inference_engine.cpp`**
- `invoke_token_callback` trampoline: return the `bool` from the user's callback
- extern "C" declaration for `LlmRuntimeTokenCallback` updated to match

**`main.cpp`**
- CLI lambda: `[](std::string token) { std::cout << ...; }` → add `return true;`

**`server/server.cpp`**
- Content provider lambda: add `std::atomic<bool> cancelled{false}` (or plain `bool` — safe here because the lambda runs on the httplib thread)
- `generate_stream` callback: check `sink.write()` return value; if it returns `false`, set `cancelled = true` and return `false` to stop generation
- Only write the `done` SSE event if `!cancelled`
- `sink.done()` called unconditionally (closes the chunked response regardless)

## Key invariant

`false` from a callback means "clean early stop" — not an error. The C layer returns `true` (success) after an early stop. Only an actual llama.cpp failure returns `false` from `llmr_llama_generate`.

## No mutex change needed

The mutex is still held for the duration of generation. But now generation terminates promptly when the client disconnects (first failed `sink.write` → callback returns false → generation loop breaks). The mutex is released almost immediately after disconnect, so other requests are unblocked quickly. A per-request timeout could be added later but is out of scope for this step.
