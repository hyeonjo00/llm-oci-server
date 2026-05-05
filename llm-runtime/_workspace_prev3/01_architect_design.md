# 설계 문서: HTTP + SSE Streaming Architecture (STEP 3)

## 1. 문제 정의

`generate_stream`의 `string_view` 콜백은 동기 호출 중에만 안전하다.
HTTP/SSE 레이어는 본질적으로 비동기 경계를 포함하므로, 소유권 이전 지점을 명확히 정의해야 한다.

```
InferenceEngine (동기, string_view)
    ↕  ← 소유권 경계
HTTP/SSE Layer (비동기 가능, string 필요)
```

---

## 2. HTTP 라이브러리 선택: cpp-httplib

**선택 이유:**
- 헤더 단일 파일 (`httplib.h`) — 빌드 시스템 변경 최소화
- C++17 지원, 스레드풀 내장, SSE용 chunked streaming 지원
- 외부 의존성 없음 (Boost, ASIO 불필요)
- 라이선스: MIT

대안(`Boost.Beast`, `Crow`)은 의존성이 무거워 STEP 3 범위에 과함.

---

## 3. 스레딩 모델: Thread-per-Request (동기 SSE)

```
[HTTP 스레드풀 스레드 — 요청당 1개]
  parse JSON
  acquire inference_mutex  ← InferenceEngine 직렬화
  set SSE headers
  generate_stream(prompt, params, callback)  ← 블로킹, 동기
    callback() → SSE 이벤트 포맷 → socket.write() → 반환  ← 동기
  write "done" event
  release inference_mutex
```

**핵심 속성:**
- `generate_stream`이 요청 스레드를 블로킹하며 완료까지 실행
- 콜백은 동일 스레드에서 동기 실행 → `string_view` async 경계 없음
- `inference_mutex`로 단일 InferenceEngine 인스턴스 직렬화 (동시 요청 대기)

---

## 4. 소유권 경계 규칙

### 4-1. 동기 SSE 쓰기 경로 (STEP 3 기본 경로)

```
invoke_token_callback
  string_view sv(text, size)    ← C 레이어로부터 차용
    ↓
  SSE 콜백 (동기)
    std::string event = "event: token\ndata: {\"text\":\"";
    event.append(sv.data(), sv.size());   ← SSE 프레이밍 위한 1회 복사
    event += "\"}\n\n";
    sink.write(event.data(), event.size());  ← 즉시 소켓 쓰기
    // sv 미저장, 미큐잉, 미캡처
```

`string_view`는 SSE 이벤트 문자열을 구성하는 시점에만 사용되고 즉시 소비된다.
`event` 지역 변수는 `write` 완료 후 소멸한다.

### 4-2. 비동기 큐 경로 (STEP 3 범위 외, 향후 참조)

비동기 큐에 넣거나 async-write할 경우 반드시 먼저 복사해야 한다:
```cpp
// 비동기 경계 진입 전: 반드시 std::string으로 복사
std::string owned(sv);
async_queue.push(std::move(owned));
```

**STEP 3는 동기 경로만 구현한다. 비동기 큐 사용 금지.**

---

## 5. 신규 모듈 구조

```
server/
├── server.h      — SseServer 클래스 선언
└── server.cpp    — 구현
```

### server.h 인터페이스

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

`InferenceEngine`을 참조로 받는다 — 소유하지 않는다. 수명 관리는 호출자(`main.cpp`) 책임.

---

## 6. InferenceEngine API 확장

현재 API의 `max_new_tokens`가 내부 상수(`kDefaultMaxNewTokens=256`)로 고정되어 있어
HTTP 요청에서 받은 값을 전달할 수 없다.

### GenerateParams 구조체 추가

```cpp
// inference_engine.h 추가
struct GenerateParams {
    int max_new_tokens = 256;
};
```

### generate_stream 오버로드 추가

```cpp
void generate_stream(
    const std::string & prompt,
    const GenerateParams & params,
    std::function<void(std::string_view)> on_token);
```

기존 오버로드(`params` 없는 버전)는 기본 `GenerateParams{}`로 위임하여 하위 호환 유지:

```cpp
void generate_stream(
    const std::string & prompt,
    std::function<void(std::string_view)> on_token) {
    generate_stream(prompt, GenerateParams{}, std::move(on_token));
}
```

---

## 7. HTTP API 설계

### POST /generate

**Request:**
```
Content-Type: application/json
{
    "prompt": "Explain DNA replication",
    "max_new_tokens": 256
}
```
`max_new_tokens` 생략 시 기본값 256 적용.

**Response Headers:**
```
HTTP/1.1 200 OK
Content-Type: text/event-stream
Cache-Control: no-cache
Connection: keep-alive
```

**SSE 이벤트 형식:**
```
event: token
data: {"text":"Hello"}

event: token
data: {"text":" world"}

event: done
data: {}
```

**에러 이벤트 (스트림 시작 후):**
```
event: error
data: {"message":"failed to generate text"}
```

---

## 8. 에러 처리 모델

| 시점 | 에러 유형 | 응답 |
|------|----------|------|
| 스트림 시작 전 | JSON 파싱 실패 | HTTP 400 + `{"error":"invalid JSON"}` |
| 스트림 시작 전 | 모델 미로드 | HTTP 503 + `{"error":"model not loaded"}` |
| 스트림 시작 전 | prompt 비어있음 | HTTP 400 + `{"error":"prompt is empty"}` |
| 스트림 진행 중 | generate 예외 | `event: error\ndata: {"message":"..."}\n\n` |
| 스트림 진행 중 | 클라이언트 연결 끊김 | sink.write 실패 → 루프 조기 종료 (run-to-completion 허용) |

---

## 9. 취소(Cancellation) 정책

**STEP 3 범위: Run-to-Completion.**

클라이언트 연결이 끊겨도 추론은 완료까지 실행된다. 토큰 쓰기 실패는 조용히 무시한다.

완전한 취소(atomic flag + callback throw)는 STEP 4 이후 과제로 분류한다.
이유: `llmr_llama_generate`가 취소 시그널을 지원하지 않으며,
C 경계를 통한 예외 전파는 단일 툴체인에서는 동작하지만 설계 범위를 벗어난다.

---

## 10. CMakeLists.txt 변경 계획

```cmake
# cpp-httplib 헤더 추가
FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.18.3
)
FetchContent_MakeAvailable(httplib)

# 스레딩 라이브러리 링크 (Linux: pthread)
find_package(Threads REQUIRED)

add_executable(llm-runtime
    main.cpp
    core/inference_engine.cpp
    bindings/llama_wrapper.cpp
    server/server.cpp          # 신규
)

target_link_libraries(llm-runtime PRIVATE
    llama  # 기존
    httplib::httplib
    Threads::Threads
)
```

---

## 11. main.cpp 모드 전환

`--serve [port]` 플래그로 서버 모드 진입:

```
# CLI 모드 (기존)
./llm-runtime model.gguf < prompt.txt

# Server 모드 (신규)
./llm-runtime --serve 8080 model.gguf
```

---

## 12. 확인 필요 항목

1. **cpp-httplib chunked SSE**: `set_chunked_content_provider`의 `DataSink`가 소켓 단절을 감지하면 false를 반환하는지 확인 필요 — 취소 경로 설계에 영향.
2. **JSON 라이브러리**: 요청 파싱과 응답 직렬화에 `nlohmann/json` 또는 수동 파싱 중 선택 필요. `nlohmann/json`은 헤더 단일 파일이므로 cpp-httplib와 동일 패턴으로 추가 가능.
3. **`string_view`의 JSON 이스케이프**: 토큰 텍스트에 `"` 또는 `\` 포함 가능. SSE `data` 필드의 JSON 값을 수동 조립하면 이스케이프 누락 버그 위험. JSON 라이브러리 사용 권장.
