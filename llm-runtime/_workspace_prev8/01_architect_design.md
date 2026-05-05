# Architect Design: max_tokens + Timeout + Prompt Validation

## Summary

클라이언트가 생성 토큰 수를 제어하고, 서버가 30초 타임아웃을 강제하며, HTTP 계층에서 과도하게 긴 프롬프트를 조기 거부하는 세 가지 기능을 추가한다.

변경 파일: `core/inference_engine.h`, `core/inference_engine.cpp`, `server/server.cpp`, `main.cpp`  
변경 불필요: `bindings/llama_wrapper.cpp`, `server/server.h`

---

## Changed Files

| 파일 | 변경 유형 | 변경 사유 |
|------|----------|----------|
| `core/inference_engine.h` | API 시그니처 변경 | `max_tokens` 파라미터 추가 |
| `core/inference_engine.cpp` | 내부 로직 변경 | `max_tokens` 전달, 상수 제거, 유효성 검사 추가 |
| `server/server.cpp` | 기능 추가 | max_tokens 추출·검증, prompt 길이 검증, 타임아웃 |
| `main.cpp` | 호출부 수정 | 새 시그니처에 맞게 `256` 명시 전달 |

---

## Detailed Design (파일별)

### core/inference_engine.h

**변경 전:**
```cpp
class InferenceEngine {
public:
    void load_model(const std::string & path);
    void generate_stream(
        const std::string & prompt,
        std::function<bool(std::string)> on_token);
};
```

**변경 후:**
```cpp
class InferenceEngine {
public:
    void load_model(const std::string & path);
    void generate_stream(
        const std::string & prompt,
        int max_tokens,
        std::function<bool(std::string)> on_token);
};
```

- `max_tokens`는 두 번째 파라미터로 추가 (prompt와 콜백 사이)
- default 값 없음 — 호출자가 항상 명시적으로 전달해야 한다
- `string_view` 노출 금지 규칙 유지: `std::string` const ref 유지
- 헤더는 public API이므로 내부 상수(`kDefaultMaxNewTokens`)를 노출하지 않는다

---

### core/inference_engine.cpp

**제거:**
```cpp
// 제거
static constexpr int kDefaultMaxNewTokens = 256;
```

**generate_stream 시그니처 변경:**
```cpp
void InferenceEngine::generate_stream(
    const std::string & prompt,
    int max_tokens,
    std::function<bool(std::string)> on_token)
```

**유효성 검사 추가 (함수 진입부):**
```cpp
if (max_tokens <= 0) {
    throw std::invalid_argument("max_tokens must be > 0");
}
```

**llmr_llama_generate 호출 변경:**
```cpp
// 변경 전
llmr_llama_generate(handle, prompt.c_str(), kDefaultMaxNewTokens, ...);

// 변경 후
llmr_llama_generate(handle, prompt.c_str(), max_tokens, ...);
```

- mutex 직렬화 및 기존 취소 메커니즘(bool 콜백 반환값)은 변경 없음
- `throw` 위치는 mutex lock 획득 이전이어도 무방 (자원 미보유 상태)

---

### server/server.cpp

#### A. prompt 길이 검증

JSON 파싱 직후, SSE 응답 설정 이전에 삽입한다.

```cpp
static constexpr std::size_t kMaxPromptBytes = 32768; // 32 KB

// prompt 추출 후
if (prompt.size() > kMaxPromptBytes) {
    res.status = 400;
    res.set_content(R"({"error":"prompt too long"})", "application/json");
    return;
}
```

- 바이트 단위 검사 (`std::string::size()` = 바이트 수)
- UTF-8 멀티바이트 문자도 바이트 단위로 계산됨 (의도된 동작)
- 기존 empty check 이후에 위치

#### B. max_tokens 추출 및 검증

```cpp
static constexpr int kDefaultMaxTokens = 256;
static constexpr int kMaxTokensLimit   = 1024;

int max_tokens = kDefaultMaxTokens;

if (body.contains("max_tokens")) {
    if (!body["max_tokens"].is_number_integer()) {
        res.status = 400;
        res.set_content(R"({"error":"max_tokens must be an integer"})", "application/json");
        return;
    }
    max_tokens = body["max_tokens"].get<int>();
    if (max_tokens <= 0) {
        res.status = 400;
        res.set_content(R"({"error":"max_tokens must be > 0"})", "application/json");
        return;
    }
    if (max_tokens > kMaxTokensLimit) {
        max_tokens = kMaxTokensLimit; // 클램프, 에러 아님
    }
}
```

- `body["max_tokens"]` 키 부재 시 → `kDefaultMaxTokens` (256)
- 정수가 아닌 경우 → 400
- `<= 0` → 400
- `> 1024` → 1024로 클램프 (에러 응답 없음, 조용한 제한)

#### C. 타임아웃

청크 콘텐츠 프로바이더 람다 진입 직전에 시작 시각을 캡처한다.

```cpp
static constexpr long long kTimeoutSeconds = 30;

auto start_time = std::chrono::steady_clock::now();
bool timed_out  = false;
bool cancelled  = false;
```

콜백(on_token 람다) 내부, 매 토큰마다 경과 시간 체크:

```cpp
auto on_token = [&](std::string token) -> bool {
    auto elapsed = std::chrono::steady_clock::now() - start_time;
    if (std::chrono::duration_cast<std::chrono::seconds>(elapsed).count()
            >= kTimeoutSeconds) {
        timed_out = true;
        return false; // 생성 취소
    }

    // 정상 토큰 전송
    std::string data = "data: " + token + "\n\n";
    if (!sink.write(data.c_str(), data.size())) {
        cancelled = true;
        return false;
    }
    return true;
};
```

콘텐츠 프로바이더 완료 후 타임아웃 이벤트 전송:

```cpp
// generate_stream 반환 후
if (timed_out) {
    std::string err_event =
        "event: error\ndata: {\"message\":\"timeout\"}\n\n";
    // sink.write 실패(연결 끊김) 시 조용히 무시
    sink.write(err_event.c_str(), err_event.size());
}
```

- `timed_out`과 `cancelled`는 독립적인 bool 플래그
- `cancelled = true`는 클라이언트 연결 끊김을 의미 (sink.write 실패)
- `timed_out = true`는 서버 측 타임아웃을 의미
- 타임아웃 이후 `sink.write` 실패 시 (이미 연결 끊김) → 이벤트 전송 생략 (반환값 무시)

#### D. generate_stream 호출

```cpp
engine.generate_stream(prompt, max_tokens, on_token);
```

---

### main.cpp

```cpp
static constexpr int kCliMaxTokens = 256;

// 변경 전
engine.generate_stream(prompt, callback);

// 변경 후
engine.generate_stream(prompt, kCliMaxTokens, callback);
```

- CLI 전용 상수 `kCliMaxTokens = 256`을 로컬에서 관리
- 서버의 `kDefaultMaxTokens`와 값은 같지만 각자 독립적으로 정의
- 향후 CLI에서 별도 값으로 조정 가능

---

## Validation Rules

| 대상 | 조건 | 처리 | 계층 |
|------|------|------|------|
| prompt | 비어있음 | 400 `{"error":"prompt is empty"}` | server |
| prompt | > 32768 바이트 | 400 `{"error":"prompt too long"}` | server |
| max_tokens | 키 없음 | 기본값 256 적용 | server |
| max_tokens | 정수 아님 | 400 `{"error":"max_tokens must be an integer"}` | server |
| max_tokens | <= 0 | 400 `{"error":"max_tokens must be > 0"}` | server |
| max_tokens | > 1024 | 1024로 클램프 (조용한 제한) | server |
| max_tokens | <= 0 | `std::invalid_argument` throw | engine |

engine 레이어의 `throw`는 server에서 전달한 값이 이미 검증됐어도, engine 자체의 방어적 검사로 유지한다.

---

## Constants

| 상수명 | 값 | 위치 | 용도 |
|--------|----|------|------|
| `kDefaultMaxTokens` | 256 | `server/server.cpp` | max_tokens 미지정 시 기본값 |
| `kMaxTokensLimit` | 1024 | `server/server.cpp` | 클램프 상한 |
| `kMaxPromptBytes` | 32768 | `server/server.cpp` | 프롬프트 최대 바이트 |
| `kTimeoutSeconds` | 30 | `server/server.cpp` | 요청 타임아웃 (초) |
| `kCliMaxTokens` | 256 | `main.cpp` | CLI 모드 기본 max_tokens |
| ~~`kDefaultMaxNewTokens`~~ | ~~256~~ | ~~`inference_engine.cpp`~~ | **제거** |

---

## Data Flow

```
[Client HTTP Request]
    │
    ▼
[server.cpp: JSON 파싱]
    │
    ├─ prompt empty?       → 400 {"error":"prompt is empty"}
    ├─ prompt > 32KB?      → 400 {"error":"prompt too long"}
    ├─ max_tokens 추출
    │    ├─ 없음           → 256 (default)
    │    ├─ 정수 아님      → 400
    │    ├─ <= 0           → 400
    │    └─ > 1024         → 클램프 to 1024
    │
    ▼
[server.cpp: SSE 스트리밍 설정]
    │  start_time = now()
    │  timed_out = false
    │  cancelled = false
    │
    ▼
[InferenceEngine::generate_stream(prompt, max_tokens, on_token)]
    │
    │  [engine.cpp: 유효성 검사]
    │    max_tokens <= 0? → throw invalid_argument
    │
    ▼
[llmr_llama_generate(handle, prompt, max_tokens, callback, ...)]
    │
    │  [on_token 콜백 (매 토큰)]
    │    ├─ elapsed >= 30s?    → timed_out=true, return false (취소)
    │    ├─ sink.write 실패?   → cancelled=true, return false (취소)
    │    └─ 정상              → SSE "data: <token>\n\n" 전송
    │
    ▼
[generate_stream 반환]
    │
    ├─ timed_out == true?
    │    └─ sink.write("event: error\ndata: {\"message\":\"timeout\"}\n\n")
    │         (실패 시 무시)
    │
    └─ SSE "data: [DONE]\n\n" 전송 (정상 완료 시)
```

---

## Invariants (지켜야 할 불변 조건)

1. **시그니처 일관성**: `generate_stream`의 `max_tokens` 파라미터는 항상 호출자가 명시한다. default 값은 engine 레이어에 존재하지 않는다.

2. **이중 방어**: server에서 `max_tokens <= 0`을 400으로 거부하더라도, engine에서도 독립적으로 `throw`한다. 호출 경로가 server 외에 CLI 등 여러 경로이므로 engine 자체 검증을 생략하지 않는다.

3. **취소 메커니즘 보존**: `on_token` 콜백이 `false`를 반환하는 것이 취소 신호다. 타임아웃(`timed_out`)과 연결 끊김(`cancelled`) 모두 `return false`로 처리하며, 취소 구분은 플래그로만 한다.

4. **mutex 직렬화 유지**: engine 내 mutex lock/unlock 패턴은 변경하지 않는다. `max_tokens` 추가는 mutex 구조에 영향을 주지 않는다.

5. **소유권 안전성**: `start_time`, `timed_out`, `cancelled`는 모두 콘텐츠 프로바이더 람다와 같은 스코프에서 선언되어 람다 캡처(`[&]`) 시 댕글링 참조가 발생하지 않는다.

6. **string_view 금지**: public API(`inference_engine.h`)에 `std::string_view`를 노출하지 않는다. 내부 전달은 `const std::string &` 유지.

7. **wrapper 불변**: `bindings/llama_wrapper.cpp`의 `llmr_llama_generate` 시그니처 및 내부 루프(`for (int i = 0; i < max_new_tokens; ++i)`)는 변경하지 않는다.

8. **클램프는 조용하게**: `max_tokens > 1024` 클램프는 에러를 반환하지 않는다. 클라이언트는 요청한 값이 제한됐음을 응답 헤더나 별도 필드로 통보받지 않는다 (현재 설계 범위 밖).

9. **타임아웃 이벤트는 best-effort**: 타임아웃 후 SSE error 이벤트 전송이 실패해도 (연결이 이미 끊김) 예외를 발생시키지 않고 반환값을 무시한다.

10. **CLI 독립성**: `main.cpp`의 `kCliMaxTokens`는 server의 `kDefaultMaxTokens`와 독립적으로 정의한다. 두 값이 우연히 같더라도 공유 상수로 합치지 않는다 (관심사 분리).
