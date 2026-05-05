# Architect Design: Observability + Production Polish (STEP 6)

## Summary

이번 변경은 llm-runtime 서버에 관측성(observability)과 프로덕션 품질을 추가한다.
외부 라이브러리 없이 `std::cerr` + `std::atomic`만 사용하며, 기존 SSE 스트리밍·취소·타임아웃 동작을 완전히 보존한다.

변경 범위:
1. `Lease::available()` → `Lease::valid()` 이름 변경
2. Pool 내부에 checkout/release/exhausted 로그 및 `assert` 추가
3. `server.cpp`에 단조 증가 request ID 및 키 이벤트 로그 추가
4. 503 응답에 `Retry-After: 2` 헤더 추가
5. `main.cpp` 서버 시작 설정 출력 구조화

---

## Changed Files

| 파일 | 변경 유형 | 주요 내용 |
|------|----------|-----------|
| `server/engine_pool.h` | 메서드 이름 변경 | `available()` → `valid()` |
| `server/engine_pool.cpp` | 기능 추가 | checkout/release/exhausted 로그, `assert`, `#include <cassert>` |
| `server/server.cpp` | 기능 추가 | `#include <atomic>`, `g_request_counter`, req_id, 키 이벤트 로그, Retry-After, `valid()` |
| `main.cpp` | 출력 변경 | 서버 시작 설정 5줄 구조화 로그 |

---

## Detailed Design (파일별 전체 변경 내용)

### server/engine_pool.h

**변경:** `Lease::available()` 메서드 이름을 `valid()`로 변경.

```cpp
#pragma once
#include "core/inference_engine.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace llm_runtime {

class EnginePool {
public:
    EnginePool(const std::string & model_path, int count);
    ~EnginePool() = default;
    EnginePool(const EnginePool &) = delete;
    EnginePool & operator=(const EnginePool &) = delete;

    class Lease {
    public:
        Lease() = default;
        ~Lease();
        Lease(const Lease &) = delete;
        Lease & operator=(const Lease &) = delete;
        Lease(Lease &&) noexcept;
        Lease & operator=(Lease &&) noexcept;

        // available() → valid() 이름 변경
        bool valid() const { return pool_ != nullptr; }
        InferenceEngine & engine();

    private:
        friend class EnginePool;
        Lease(EnginePool * pool, std::size_t index);
        EnginePool * pool_ = nullptr;
        std::size_t index_ = 0;
    };

    Lease try_checkout();

private:
    void release(std::size_t index);
    std::vector<InferenceEngine> engines_;
    std::vector<std::uint8_t> available_;
    std::mutex mutex_;
};

} // namespace llm_runtime
```

**diff 요약:**
- `-    bool available() const { return pool_ != nullptr; }`
- `+    bool valid() const { return pool_ != nullptr; }`

---

### server/engine_pool.cpp

**변경:**
1. `#include <cassert>` 추가
2. `#include <iostream>` 또는 `<iostream>` 없이 `<cstdlib>` + `<iostream>` → `std::cerr` 직접 사용 (`<iostream>` 필요)
3. `try_checkout()`: checkout 성공 시 `[pool] checkout index=X` 출력, 고갈 시 `[pool] exhausted` 출력
4. `release()`: `assert(available_[index] == 0)` 추가 후 `[pool] release index=X` 출력

```cpp
// 추가할 include (기존 include 블록 상단에 삽입)
#include <cassert>
#include <iostream>   // std::cerr (기존에 없다면 추가)

// try_checkout() 구현 (뮤텍스 잠금 내부)
Lease EnginePool::try_checkout() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::size_t i = 0; i < engines_.size(); ++i) {
        if (available_[i]) {
            available_[i] = 0;
            std::cerr << "[pool] checkout index=" << i << '\n';
            return Lease(this, i);
        }
    }
    std::cerr << "[pool] exhausted\n";
    return Lease{};
}

// release() 구현 (뮤텍스 잠금 내부)
void EnginePool::release(std::size_t index) {
    std::lock_guard<std::mutex> lock(mutex_);
    assert(available_[index] == 0);   // 이중 release 방어
    available_[index] = 1;
    std::cerr << "[pool] release index=" << index << '\n';
}
```

**assert 목적:** `release()`가 이미 반납된 인덱스에 중복 호출되는 버그를 디버그 빌드에서 즉시 감지한다. 릴리스 빌드에서는 NDEBUG로 제거되므로 성능 영향 없음.

---

### server/server.cpp

**변경 목록:**

#### (A) include 추가

```cpp
#include <atomic>   // g_request_counter
```

#### (B) 익명 namespace에 전역 카운터 추가

```cpp
namespace {

std::atomic<unsigned long long> g_request_counter{0};

// ... 기존 코드 ...

} // namespace
```

#### (C) POST "/generate" 핸들러 진입부

```cpp
svr.Post("/generate", [&pool](const httplib::Request & req, httplib::Response & res) {
    const auto req_id = ++g_request_counter;
    std::cerr << "[req=" << req_id << "] start\n";

    // ... 기존 JSON 파싱 및 검증 코드 ...
```

#### (D) pool 고갈 시 503 응답

```cpp
    auto lease = pool_.try_checkout();   // [pool] exhausted 는 try_checkout() 내부에서 출력
    if (!lease.valid()) {               // available() → valid() 변경
        res.set_header("Retry-After", "2");
        res.status = 503;
        res.set_content("{\"error\":\"engine pool exhausted\"}", "application/json");
        return;
    }
```

#### (E) content provider 람다 — req_id 캡처 및 로그

```cpp
    auto lease_ptr = std::make_shared<Lease>(std::move(lease));

    res.set_chunked_content_provider(
        "text/event-stream",
        [lease_ptr, prompt, max_tokens, req_id]   // req_id 값 캡처 추가
        (size_t, httplib::DataSink & sink) mutable {

            std::cerr << "[req=" << req_id << "] generate start\n";

            auto start_time = std::chrono::steady_clock::now();
            bool timed_out  = false;
            bool cancelled  = false;
            int  token_count = 0;   // 완료 시 done tokens=K 출력용

            lease_ptr->engine().generate_stream(
                prompt, max_tokens,
                [&](const std::string & token) -> bool {
                    // 취소 감지
                    if (sink.is_writable() == false) {
                        cancelled = true;
                        std::cerr << "[req=" << req_id << "] cancelled\n";
                        return false;
                    }
                    // 타임아웃 감지
                    auto elapsed = std::chrono::steady_clock::now() - start_time;
                    if (elapsed > std::chrono::seconds(30)) {
                        timed_out = true;
                        std::cerr << "[req=" << req_id << "] timeout\n";
                        return false;
                    }

                    ++token_count;
                    // SSE 전송 (기존 token_sse_event / sse_event 로직 유지)
                    // ... 기존 코드 ...
                    return true;
                }
            );

            if (!cancelled && !timed_out) {
                std::cerr << "[req=" << req_id << "] done tokens=" << token_count << '\n';
            }

            sink.done();
            return true;
        }
    );
```

**로그 위치 요약:**

| 로그 | 위치 |
|------|------|
| `[req=N] start` | 핸들러 진입 직후, JSON 파싱 전 |
| `[pool] checkout index=X` | `try_checkout()` 내부 — checkout 성공 시 |
| `[pool] exhausted` | `try_checkout()` 내부 — 고갈 시 |
| `[req=N] generate start` | `generate_stream()` 호출 직전 |
| `[req=N] cancelled` | `sink.is_writable() == false` 감지 후 |
| `[req=N] timeout` | 30초 경과 감지 후 |
| `[req=N] done tokens=K` | 정상 완료 시 (`!cancelled && !timed_out`) |
| `[pool] release index=X` | `release()` 내부 — Lease 소멸 시 |

---

### main.cpp

**변경:** 기존 단일 `"listening on 0.0.0.0:..."` 라인을 5줄 구조화 로그로 교체.

```cpp
// 기존 (삭제)
std::cerr << "listening on 0.0.0.0:" << port << " with " << workers << " worker(s)\n";

// 신규 (5줄)
std::cerr << "[server] workers=" << workers << '\n';
std::cerr << "[server] model=" << argv[3] << '\n';
std::cerr << "[server] max_tokens_limit=1024\n";
std::cerr << "[server] prompt_limit=32768 bytes\n";
std::cerr << "[server] listening on 0.0.0.0:" << port << '\n';
```

`max_tokens_limit`와 `prompt_limit` 값은 `server.cpp`의 검증 상수와 일치해야 한다. 상수가 변경될 경우 이 출력도 함께 변경한다 (향후 상수를 공유 헤더로 추출하는 리팩토링 권장).

---

## Sample Log Output

### 정상 요청 (workers=2, req_id=1)

```
[server] workers=2
[server] model=/models/llama-3.1-8b.gguf
[server] max_tokens_limit=1024
[server] prompt_limit=32768 bytes
[server] listening on 0.0.0.0:8080
[req=1] start
[pool] checkout index=0
[req=1] generate start
[req=1] done tokens=42
[pool] release index=0
```

### Pool 고갈 (workers=1, 동시 2개 요청)

```
[req=1] start
[pool] checkout index=0
[req=1] generate start
[req=2] start
[pool] exhausted
[req=1] done tokens=87
[pool] release index=0
```

클라이언트 req=2는 503 + `Retry-After: 2` 헤더를 수신한다.

### 클라이언트 연결 끊김 (취소)

```
[req=3] start
[pool] checkout index=1
[req=3] generate start
[req=3] cancelled
[pool] release index=1
```

### 타임아웃

```
[req=4] start
[pool] checkout index=0
[req=4] generate start
[req=4] timeout
[pool] release index=0
```

---

## Invariants

1. **SSE 스트리밍 동작 유지** — content provider 람다의 SSE 전송 로직(`token_sse_event`, `sse_event`, `sink.done()`)은 변경하지 않는다.
2. **취소/타임아웃 동작 유지** — 콜백 반환값(`false`)으로 스트리밍을 중단하는 기존 메커니즘을 그대로 사용한다.
3. **전역 inference mutex 미도입** — 엔진별 독립 실행, Pool 수준 mutex만 사용한다.
4. **`llama_wrapper.cpp` 미수정** — C/llama.cpp 레이어는 변경 범위 외.
5. **API 시그니처 변경 없음** — `Lease` 이동/소멸 시그니처, `EnginePool::try_checkout()` 시그니처 유지. `valid()`는 `available()`의 순수 이름 변경.
6. **외부 라이브러리 없음** — `std::cerr`, `std::atomic`, `<cassert>`만 사용. 로깅 프레임워크 미도입.
7. **`\n` 사용** — `std::endl` 대신 `'\n'` 사용으로 flush 오버헤드 회피.
8. **assert는 디버그 빌드 전용** — `NDEBUG` 정의 시 자동 제거되므로 릴리스 성능에 영향 없음.
