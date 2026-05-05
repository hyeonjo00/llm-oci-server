#include "server/server.h"
#include "server/logger.h"

#include <httplib.h>
#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <memory>
#include <string>

namespace llm_runtime {
namespace {

std::atomic<unsigned long long> g_request_counter{0};

constexpr int kDefaultMaxTokens         = 256;
constexpr int kMaxTokensLimit           = 1024;
constexpr std::size_t kMaxPromptBytes   = 32768;
constexpr long long kTimeoutSeconds     = 30;

std::string sse_event(const std::string & name, const nlohmann::json & data) {
    std::string payload = data.dump();
    std::string result;
    result.reserve(16 + name.size() + payload.size());
    result.append("event: ");
    result.append(name);
    result.append("\ndata: ");
    result.append(payload);
    result.append("\n\n");
    return result;
}

std::string token_sse_event(const std::string & text) {
    std::string escaped = nlohmann::json(text).dump();
    std::string result;
    result.reserve(30 + escaped.size());
    result.append("event: token\ndata: {\"text\":");
    result.append(escaped);
    result.append("}\n\n");
    return result;
}

} // namespace

struct SseServer::Impl {
    httplib::Server svr;
};

SseServer::SseServer(EnginePool & pool)
    : pool_(pool), impl_(std::make_unique<Impl>()) {
    impl_->svr.set_payload_max_length(4 * 1024 * 1024);
    impl_->svr.Post("/generate", [this](const httplib::Request & req, httplib::Response & res) {
        const auto req_id = ++g_request_counter;
        LOG_INFO("[req=" + std::to_string(req_id) + "] start");

        nlohmann::json body;
        try {
            body = nlohmann::json::parse(req.body);
        } catch (const std::exception &) {
            res.status = 400;
            res.set_content("{\"error\":\"invalid JSON\"}", "application/json");
            return;
        }

        if (!body.contains("prompt") || !body["prompt"].is_string()) {
            res.status = 400;
            res.set_content("{\"error\":\"missing or invalid prompt\"}", "application/json");
            return;
        }

        const std::string prompt = body["prompt"].get<std::string>();
        if (prompt.empty()) {
            res.status = 400;
            res.set_content("{\"error\":\"prompt is empty\"}", "application/json");
            return;
        }

        if (prompt.size() > kMaxPromptBytes) {
            res.status = 400;
            res.set_content("{\"error\":\"prompt too long\"}", "application/json");
            return;
        }

        int max_tokens = kDefaultMaxTokens;
        if (body.contains("max_tokens")) {
            if (!body["max_tokens"].is_number_integer()) {
                res.status = 400;
                res.set_content("{\"error\":\"max_tokens must be an integer\"}", "application/json");
                return;
            }
            max_tokens = body["max_tokens"].get<int>();
            if (max_tokens <= 0) {
                res.status = 400;
                res.set_content("{\"error\":\"max_tokens must be > 0\"}", "application/json");
                return;
            }
            if (max_tokens > kMaxTokensLimit) {
                max_tokens = kMaxTokensLimit;
            }
        }

        auto lease = pool_.try_checkout(req_id);
        if (!lease.valid()) {
            LOG_WARN("[req=" + std::to_string(req_id) + "] pool exhausted ??503");
            res.set_header("Retry-After", "2");
            res.status = 503;
            res.set_content(
                "{\"error\":\"all inference workers are busy\"}",
                "application/json");
            return;
        }

        auto lease_ptr = std::make_shared<EnginePool::Lease>(std::move(lease));

        res.set_header("Cache-Control", "no-cache");
        res.set_header("X-Accel-Buffering", "no");

        res.set_chunked_content_provider(
            "text/event-stream",
            [lease_ptr, prompt, max_tokens, req_id]
            (size_t, httplib::DataSink & sink) mutable {
                LOG_INFO("[req=" + std::to_string(req_id) + "] generate start");
                const auto start_time = std::chrono::steady_clock::now();
                bool timed_out      = false;
                bool timeout_logged = false;
                bool cancel_logged  = false;
                bool cancelled      = false;
                int token_count     = 0;
                try {
                    lease_ptr->engine().generate_stream(
                        prompt,
                        max_tokens,
                        [&sink, &start_time, &timed_out, &timeout_logged,
                         &cancelled, &cancel_logged,
                         &token_count, req_id](std::string token) {
                            const auto elapsed =
                                std::chrono::steady_clock::now() - start_time;
                            if (std::chrono::duration_cast<std::chrono::seconds>(elapsed)
                                    .count() >= kTimeoutSeconds) {
                                timed_out = true;
                                if (!timeout_logged) {
                                    LOG_WARN("[req=" + std::to_string(req_id) + "] timeout");
                                    timeout_logged = true;
                                }
                                return false;
                            }
                            const std::string event = token_sse_event(token);
                            if (!sink.write(event.data(), event.size())) {
                                cancelled = true;
                                if (!cancel_logged) {
                                    LOG_WARN("[req=" + std::to_string(req_id) + "] client disconnected");
                                    cancel_logged = true;
                                }
                                return false;
                            }
                            ++token_count;
                            return true;
                        });
                    if (timed_out) {
                        const std::string timeout_event =
                            sse_event("error", {{"message", "timeout"}});
                        if (!sink.write(timeout_event.data(), timeout_event.size())) {
                            LOG_WARN("[req=" + std::to_string(req_id)
                                     + "] sink.write failed (timeout SSE)");
                        }
                    } else if (!cancelled) {
                        LOG_INFO("[req=" + std::to_string(req_id)
                                 + "] done tokens=" + std::to_string(token_count));
                        const std::string done =
                            sse_event("done", nlohmann::json::object());
                        if (!sink.write(done.data(), done.size())) {
                            LOG_WARN("[req=" + std::to_string(req_id)
                                     + "] sink.write failed (done SSE)");
                        }
                    }
                } catch (const std::exception & ex) {
                    LOG_ERROR("[req=" + std::to_string(req_id)
                              + "] exception: " + ex.what());
                    const std::string err =
                        sse_event("error", {{"message", ex.what()}});
                    if (!sink.write(err.data(), err.size())) {
                        LOG_WARN("[req=" + std::to_string(req_id)
                                 + "] sink.write failed (error SSE)");
                    }
                }
                sink.done();
                return true;
            });
    });
}

SseServer::~SseServer() = default;

void SseServer::listen(const std::string & host, int port) {
    impl_->svr.listen(host.c_str(), port);
}

void SseServer::stop() {
    impl_->svr.stop();
}

} // namespace llm_runtime
