# 구현 계획: HTTP + SSE Streaming (STEP 3)

## 작업 순서

### Step A: 의존성 추가 (CMakeLists.txt)

```cmake
include(FetchContent)

FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.18.3
)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
)
FetchContent_MakeAvailable(httplib nlohmann_json)

find_package(Threads REQUIRED)
```

`target_link_libraries`에 추가:
```cmake
target_link_libraries(llm-runtime PRIVATE
    llama
    httplib::httplib
    nlohmann_json::nlohmann_json
    Threads::Threads
)
```

`server/server.cpp`를 `add_executable` 소스 목록에 추가.

**설계 이탈 없음.**

---

### Step B: InferenceEngine API 확장

#### core/inference_engine.h

`GenerateParams` 구조체를 `InferenceEngine` 클래스 선언 앞에 추가:
```cpp
struct GenerateParams {
    int max_new_tokens = 256;
};
```

기존 `generate_stream` 시그니처 유지 + 새 오버로드 추가:
```cpp
void generate_stream(
    const std::string & prompt,
    const GenerateParams & params,
    std::function<void(std::string_view)> on_token);
```

#### core/inference_engine.cpp

기존 구현을 params 오버로드로 이동:
```cpp
void InferenceEngine::generate_stream(
    const std::string & prompt,
    const GenerateParams & params,
    std::function<void(std::string_view)> on_token) {
    char error[kErrorBufferSize] = {};
    if (!llmr_llama_generate(
            impl_->handle,
            prompt.c_str(),
            params.max_new_tokens,      // ← kDefaultMaxNewTokens 대신 params 값 사용
            invoke_token_callback,
            &on_token,
            error,
            sizeof(error))) {
        throw std::runtime_error(checked_error("failed to generate text", error));
    }
}

void InferenceEngine::generate_stream(
    const std::string & prompt,
    std::function<void(std::string_view)> on_token) {
    generate_stream(prompt, GenerateParams{}, std::move(on_token));
}
```

`kDefaultMaxNewTokens` 상수 제거 (params 기본값이 256으로 동일 역할).

---

### Step C: server/server.h

```cpp
#pragma once

#include "core/inference_engine.h"
#include <string>

namespace llm_runtime {

class SseServer {
public:
    explicit SseServer(InferenceEngine & engine);

    void listen(const std::string & host, int port);
    void stop();

private:
    InferenceEngine & engine_;
};

} // namespace llm_runtime
```

---

### Step D: server/server.cpp

핵심 구현 구조:

```cpp
#include "server/server.h"

#include <httplib.h>
#include <nlohmann/json.hpp>
#include <mutex>
#include <string>
#include <string_view>

namespace llm_runtime {

struct SseServer::Impl {
    httplib::Server svr;
    std::mutex inference_mutex;
};

SseServer::SseServer(InferenceEngine & engine) : engine_(engine) {}

void SseServer::listen(const std::string & host, int port) {
    httplib::Server svr;
    std::mutex inference_mutex;

    svr.Post("/generate", [&](const httplib::Request & req, httplib::Response & res) {
        // 1. JSON 파싱
        nlohmann::json body;
        try {
            body = nlohmann::json::parse(req.body);
        } catch (...) {
            res.status = 400;
            res.set_content("{\"error\":\"invalid JSON\"}", "application/json");
            return;
        }

        const std::string prompt = body.value("prompt", "");
        if (prompt.empty()) {
            res.status = 400;
            res.set_content("{\"error\":\"prompt is empty\"}", "application/json");
            return;
        }

        GenerateParams params;
        params.max_new_tokens = body.value("max_new_tokens", 256);

        // 2. SSE 헤더
        res.set_header("Cache-Control", "no-cache");

        // 3. 동기 SSE 스트리밍
        res.set_chunked_content_provider(
            "text/event-stream",
            [&, prompt, params](size_t, httplib::DataSink & sink) mutable {
                std::lock_guard<std::mutex> lock(inference_mutex);
                try {
                    engine_.generate_stream(
                        prompt,
                        params,
                        [&sink](std::string_view token) {
                            // 소유권 경계: string_view → SSE 프레임 문자열 (1회 복사)
                            nlohmann::json data;
                            data["text"] = std::string(token);  // JSON 이스케이프 보장
                            const std::string event =
                                "event: token\ndata: " + data.dump() + "\n\n";
                            sink.write(event.data(), event.size());
                        });
                    sink.write("event: done\ndata: {}\n\n", 24);
                } catch (const std::exception & ex) {
                    nlohmann::json err;
                    err["message"] = ex.what();
                    const std::string event =
                        "event: error\ndata: " + err.dump() + "\n\n";
                    sink.write(event.data(), event.size());
                }
                sink.done();
                return true;
            });
    });

    svr.listen(host.c_str(), port);
}

void SseServer::stop() { /* svr.stop() — PIMPL 필요 시 */ }

} // namespace llm_runtime
```

**소유권 규칙 준수 체크:**
- `string_view token`은 `nlohmann::json` 생성자에서 `std::string(token)`으로 복사됨 ✅
- `string_view`를 저장, 큐잉, 비동기 캡처하지 않음 ✅
- 복사는 JSON 이스케이프를 위해 필요 (`"`, `\` 토큰 처리)

---

### Step E: main.cpp 모드 분기

```cpp
// --serve [port] 플래그 감지
if (argc == 3 && std::string(argv[1]) == "--serve") {
    const int port = std::stoi(argv[2]);
    const std::string model_path = argv[3];  // argc==4 필요 → argument 파싱 수정

    llm_runtime::InferenceEngine engine;
    engine.load_model(model_path);

    llm_runtime::SseServer server(engine);
    server.listen("0.0.0.0", port);
    return 0;
}
```

정확한 argument 구조는 구현 시 확정. 예:
```
./llm-runtime model.gguf            # CLI 모드 (기존)
./llm-runtime --serve 8080 model.gguf   # 서버 모드
```

---

## 파일 변경 요약

| 파일 | 작업 | 비고 |
|------|------|------|
| `CMakeLists.txt` | httplib, nlohmann/json FetchContent 추가, Threads 링크 | |
| `core/inference_engine.h` | `GenerateParams` 추가, params 오버로드 추가 | 기존 오버로드 유지 |
| `core/inference_engine.cpp` | params 오버로드 구현, 기존 위임 | `kDefaultMaxNewTokens` 제거 |
| `server/server.h` | 신규 | SseServer 선언 |
| `server/server.cpp` | 신규 | httplib + SSE 구현 |
| `main.cpp` | `--serve` 분기 추가 | 기존 CLI 경로 유지 |

---

## 미결 사항

1. **SseServer PIMPL**: `httplib::Server`를 헤더에 노출하지 않으려면 PIMPL 적용 필요.
   현재 설계는 `server.cpp` 내에서 httplib를 지역으로 사용하므로 헤더 노출 없음.
   `stop()` 구현을 위해 PIMPL 또는 `httplib::Server` 멤버 필요 — 구현 시 결정.

2. **FetchContent vs 로컬 서브모듈**: 인터넷 접근이 불가한 환경이면
   `third_party/` 디렉토리에 헤더 파일을 수동 배치하는 방식으로 대체.

3. **inference_mutex 범위**: `std::lock_guard`가 전체 generate_stream 기간을 점유.
   요청이 쌓이면 순차 대기. 동시 처리를 위해서는 엔진 인스턴스 풀이 필요 (STEP 4).
