# Architect Design: Timeout Accuracy + SSE Allocation Fix

## Summary

`server/server.cpp`에 존재하는 두 가지 WARN 사항과 추가 최적화를 반영한다.

1. **Fix 1**: `start_time` 측정 시점을 mutex 획득 이후로 이동 → 실제 추론 시간에 대한 타임아웃 정확도 확보
2. **Fix 2**: `sse_event` 헬퍼 내부 문자열 연결을 `reserve` + `append` 방식으로 교체 → 임시 객체 제거
3. **Fix 3**: 토큰 전용 SSE 이벤트 함수 `token_sse_event` 추가 → 토큰 콜백마다 발생하는 `nlohmann::json` 객체 생성 비용 제거

변경 범위: `server/server.cpp` 단독. 헤더, 다른 소스 파일 무수정.

---

## Changed File

| 파일 | 변경 유형 |
|------|----------|
| `server/server.cpp` | 수정 (implementation-only) |

---

## Detailed Design

### Fix 1: start_time 이동

**원인 분석**

```cpp
// 기존: lock 획득 전에 start_time 설정
const auto start_time = std::chrono::steady_clock::now();  // ← mutex 대기 시간 포함됨
bool timed_out = false;
bool cancelled = false;
{
    std::lock_guard<std::mutex> lock(impl_->inference_mutex);
    ...
}
```

`impl_->inference_mutex`는 동시 추론을 직렬화한다. 선행 요청이 추론 중이면 후속 요청은 lock 획득까지 대기하는데, 이 대기 시간이 `kTimeoutSeconds` (30초)에 포함된다. 결과적으로 실제 추론에 사용할 수 있는 시간이 줄어든다.

**수정 방향**

`start_time`, `timed_out`, `cancelled`를 `lock_guard` 블록 내부로 이동하면 lock 획득 직후부터 타이머가 시작된다. 세 변수를 캡처하는 람다는 이미 같은 블록 내에 있으므로 캡처 리스트(`[&sink, &start_time, &timed_out, &cancelled]`) 변경 없이 동작한다.

```cpp
// 수정 후
{
    std::lock_guard<std::mutex> lock(impl_->inference_mutex);
    const auto start_time = std::chrono::steady_clock::now();  // ← lock 획득 후 시작
    bool timed_out = false;
    bool cancelled = false;
    ...
}
```

---

### Fix 2: sse_event 최적화

**원인 분석**

```cpp
// 기존
return "event: " + name + "\ndata: " + data.dump() + "\n\n";
```

`operator+`는 매 호출마다 임시 `std::string`을 생성한다. 위 표현식은 최대 4번의 `new`/복사를 유발한다. `sse_event`는 `done`, `error` 이벤트 외에도 과거 토큰 경로에서도 호출되었으므로 누적 비용이 있었다.

**수정 방향**

최종 크기를 미리 계산해 단일 `reserve` 후 `append`로 조립한다.

```cpp
std::string sse_event(const std::string & name, const nlohmann::json & data) {
    std::string payload = data.dump();
    std::string result;
    // "event: "(7) + name + "\ndata: "(7) + payload + "\n\n"(2) = 16 + name + payload
    result.reserve(16 + name.size() + payload.size());
    result.append("event: ");
    result.append(name);
    result.append("\ndata: ");
    result.append(payload);
    result.append("\n\n");
    return result;
}
```

- `payload`를 먼저 `dump()`하여 크기를 확정한 뒤 `reserve`에 사용
- `append`는 재할당 없이 이미 예약된 버퍼에 복사
- `sse_event`는 `done` / `error` 이벤트에 계속 사용

---

### Fix 3: token_sse_event 추가

**원인 분석**

```cpp
// 기존 콜백 내부
const std::string event = sse_event("token", {{"text", std::move(token)}});
```

토큰마다:
1. `nlohmann::json` 객체 생성 (`{{"text", token}}`)
2. `data.dump()` → JSON 문자열 직렬화
3. `sse_event` 내 문자열 조립

단계 1이 불필요한 중간 JSON 객체를 만든다. 토큰 이벤트는 항상 `{"text":"<value>"}` 포맷이므로 구조가 고정되어 있다.

**수정 방향**

익명 namespace에 `token_sse_event` 함수를 추가한다. 문자열을 JSON 문자열로 직렬화하는 데는 `nlohmann::json(text).dump()`를 사용한다(이스케이프 처리를 올바르게 수행). 객체 생성 없이 직접 포맷을 조립한다.

```cpp
std::string token_sse_event(const std::string & text) {
    std::string escaped = nlohmann::json(text).dump();  // 이스케이프 포함 JSON string
    std::string result;
    // "event: token\ndata: {\"text\":"(24) + escaped + "}\n\n"(3) = 27 + escaped
    result.reserve(27 + escaped.size());
    result.append("event: token\ndata: {\"text\":");
    result.append(escaped);
    result.append("}\n\n");
    return result;
}
```

콜백 내 사용:

```cpp
// 수정 후 (std::move 불필요: const ref로 수신)
const std::string event = token_sse_event(token);
```

`nlohmann::json(text).dump()`는 `std::string`을 JSON string 리터럴(따옴표 포함, 특수문자 이스케이프)로 변환하므로 보안 및 포맷 정확성이 보장된다.

---

## Final Code (변경된 부분만)

### 익명 namespace 전체 (sse_event 수정 + token_sse_event 추가)

```cpp
namespace {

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
    result.reserve(27 + escaped.size());
    result.append("event: token\ndata: {\"text\":");
    result.append(escaped);
    result.append("}\n\n");
    return result;
}

} // namespace
```

### chunked_content_provider 람다 내부 (start_time 이동 + token_sse_event 사용)

```cpp
res.set_chunked_content_provider(
    "text/event-stream",
    [this, prompt, max_tokens](size_t, httplib::DataSink & sink) {
        {
            std::lock_guard<std::mutex> lock(impl_->inference_mutex);
            const auto start_time = std::chrono::steady_clock::now();
            bool timed_out = false;
            bool cancelled = false;
            try {
                engine_.generate_stream(
                    prompt,
                    max_tokens,
                    [&sink, &start_time, &timed_out, &cancelled](std::string token) {
                        const auto elapsed =
                            std::chrono::steady_clock::now() - start_time;
                        if (std::chrono::duration_cast<std::chrono::seconds>(elapsed)
                                .count() >= kTimeoutSeconds) {
                            timed_out = true;
                            return false;
                        }
                        const std::string event = token_sse_event(token);
                        if (!sink.write(event.data(), event.size())) {
                            cancelled = true;
                            return false;
                        }
                        return true;
                    });
                if (timed_out) {
                    const std::string timeout_event =
                        sse_event("error", {{"message", "timeout"}});
                    sink.write(timeout_event.data(), timeout_event.size());
                } else if (!cancelled) {
                    const std::string done =
                        sse_event("done", nlohmann::json::object());
                    sink.write(done.data(), done.size());
                }
            } catch (const std::exception & ex) {
                const std::string err =
                    sse_event("error", {{"message", ex.what()}});
                sink.write(err.data(), err.size());
            }
        }
        sink.done();
        return true;
    });
```

---

## Invariants

| # | 불변 조건 | 유지 여부 |
|---|----------|----------|
| 1 | API 시그니처 변경 없음 (`generate_stream`, `listen`, `stop`) | 유지 |
| 2 | mutex 유지, 구조 변경 없음 | 유지 — `lock_guard` 블록 범위만 확장 |
| 3 | SSE 이벤트 포맷: `event: <name>\ndata: <json>\n\n` | 유지 — `token_sse_event`도 동일 포맷 생성 |
| 4 | 취소 메커니즘 (bool 콜백 + cancelled/timed_out 플래그) | 유지 — 플래그 선언 위치만 변경 |
| 5 | `llama_wrapper.cpp` 미수정 | 유지 |
| 6 | JSON 이스케이프 정확성 | 유지 — `nlohmann::json(text).dump()` 사용 |
