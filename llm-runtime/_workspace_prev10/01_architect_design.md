# Architect Design: Multi-Engine Pool (STEP 5)

## Summary

현재 `SseServer`는 단일 `InferenceEngine`을 보유하고 전역 `inference_mutex`로 모든 요청을 직렬화한다. 이 설계는 다음 문제를 해결한다.

- **병렬 처리 불가**: mutex로 인해 요청이 순차 처리됨
- **단일 엔진 의존**: 엔진 1개가 점유되면 나머지 요청은 무기한 대기

**Multi-Engine Pool** 설계는 `N`개의 `InferenceEngine`을 풀로 관리하고, 요청마다 엔진을 체크아웃/반환하는 RAII 패턴을 도입한다. 풀 고갈 시 블로킹 없이 즉시 503을 반환한다.

---

## Changed / New Files

| 파일 | 변경 유형 | 내용 |
|------|----------|------|
| `server/engine_pool.h` | **신규** | `EnginePool` 클래스 + `Lease` RAII 핸들 |
| `server/engine_pool.cpp` | **신규** | `EnginePool` / `Lease` 구현 |
| `server/server.h` | **수정** | `InferenceEngine &` → `EnginePool &` |
| `server/server.cpp` | **수정** | `inference_mutex` 제거, `try_checkout()` + 503 반환 |
| `main.cpp` | **수정** | `--workers N` 인수 파싱, `EnginePool` 생성 |
| `CMakeLists.txt` | **수정** | `engine_pool.cpp` 빌드 대상 추가 |

변경하지 않는 파일: `core/inference_engine.h`, `core/inference_engine.cpp`, `bindings/llama_wrapper.cpp`

---

## Detailed Design

### server/engine_pool.h

```cpp
#pragma once
#include "core/inference_engine.h"
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace llm_runtime {

class EnginePool {
public:
    // model_path에서 count개의 InferenceEngine을 로드
    // count == 0 또는 count > 4이면 throw std::invalid_argument
    EnginePool(const std::string & model_path, int count);

    ~EnginePool() = default;
    EnginePool(const EnginePool &) = delete;
    EnginePool & operator=(const EnginePool &) = delete;

    // RAII 체크아웃 핸들
    // 생성 시 엔진을 풀에서 꺼냄, 소멸 시 자동 반환
    // 풀이 고갈됐으면 available() == false
    class Lease {
    public:
        Lease() = default;  // 빈 Lease (available() == false)
        ~Lease();           // 소멸 시 pool->release(index) 호출
        Lease(const Lease &) = delete;
        Lease & operator=(const Lease &) = delete;
        Lease(Lease &&) noexcept;
        Lease & operator=(Lease &&) noexcept;

        bool available() const { return pool_ != nullptr; }
        InferenceEngine & engine();  // available() == false이면 throw

    private:
        friend class EnginePool;
        Lease(EnginePool * pool, std::size_t index);
        EnginePool * pool_ = nullptr;
        std::size_t index_ = 0;
    };

    // 사용 가능한 엔진이 있으면 Lease 반환 (available() == true)
    // 없으면 빈 Lease 반환 (available() == false) — 블로킹 없음
    Lease try_checkout();

private:
    void release(std::size_t index);

    std::vector<InferenceEngine> engines_;
    std::vector<bool> available_;  // true = 사용 가능
    std::mutex mutex_;
};

} // namespace llm_runtime
```

**설계 결정:**

- `Lease`는 non-blocking 체크아웃의 결과물. 빈 `Lease`는 503 반환 신호.
- `EnginePool::release(index)`는 `Lease` 소멸자에서 호출 → RAII 보장.
- `engines_`는 `std::vector<InferenceEngine>` — `InferenceEngine`이 이동 가능(`InferenceEngine(InferenceEngine &&) noexcept` 선언됨)하므로 가능.
- `available_`는 `std::vector<bool>` — 비트벡터로 공간 효율적. 개수가 최대 4이므로 성능 문제 없음.
- `mutex_`는 풀 상태(`available_`) 보호에만 사용. 추론 실행 중에는 mutex를 보유하지 않음.
- `EnginePool`은 복사 불가. `engines_`가 복사 불가(`InferenceEngine` 복사 삭제됨)이기도 하므로 일관성 유지.

**생성자 동작:**
```
EnginePool(model_path, count):
    validate: 1 <= count <= 4, 아니면 throw std::invalid_argument
    engines_.resize(count)        // InferenceEngine 기본 생성 (N개)
    available_.assign(count, true)
    for each engine: engine.load_model(model_path)
```

직렬 로딩. 하나라도 실패하면 예외 전파 (이미 로드된 엔진은 `engines_` 소멸자에서 정리됨).

---

### server/engine_pool.cpp

```cpp
#include "server/engine_pool.h"
#include <stdexcept>

namespace llm_runtime {

// ── EnginePool ────────────────────────────────────────────────────────────────

EnginePool::EnginePool(const std::string & model_path, int count) {
    if (count <= 0 || count > 4) {
        throw std::invalid_argument("worker count must be between 1 and 4");
    }
    engines_.resize(static_cast<std::size_t>(count));
    available_.assign(static_cast<std::size_t>(count), true);
    for (auto & engine : engines_) {
        engine.load_model(model_path);
    }
}

EnginePool::Lease EnginePool::try_checkout() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (std::size_t i = 0; i < available_.size(); ++i) {
        if (available_[i]) {
            available_[i] = false;
            return Lease(this, i);
        }
    }
    return Lease{};   // 빈 Lease — 풀 고갈
}

void EnginePool::release(std::size_t index) {
    std::lock_guard<std::mutex> lock(mutex_);
    available_[index] = true;
}

// ── EnginePool::Lease ─────────────────────────────────────────────────────────

EnginePool::Lease::Lease(EnginePool * pool, std::size_t index)
    : pool_(pool), index_(index) {}

EnginePool::Lease::~Lease() {
    if (pool_ != nullptr) {
        pool_->release(index_);
    }
}

EnginePool::Lease::Lease(Lease && other) noexcept
    : pool_(other.pool_), index_(other.index_) {
    other.pool_ = nullptr;
}

EnginePool::Lease & EnginePool::Lease::operator=(Lease && other) noexcept {
    if (this != &other) {
        if (pool_ != nullptr) {
            pool_->release(index_);   // 기존 보유 엔진 먼저 반환
        }
        pool_  = other.pool_;
        index_ = other.index_;
        other.pool_ = nullptr;
    }
    return *this;
}

InferenceEngine & EnginePool::Lease::engine() {
    if (pool_ == nullptr) {
        throw std::logic_error("no engine leased");
    }
    return pool_->engines_[index_];
}

} // namespace llm_runtime
```

**주요 구현 포인트:**

- `try_checkout()`: mutex 보유 중 `Lease` 객체 반환. `Lease` 생성자 자체는 경량 (포인터·인덱스 저장만)이므로 mutex 내에서 안전.
- `release()`: mutex를 짧게 보유하고 `available_[index] = true`만 수행.
- 이동 대입 연산자: 기존 보유 엔진을 먼저 `release()` 후 새 엔진 소유권 취득. 자기 대입 보호(`this != &other`) 포함.

---

### server/server.h

```cpp
#pragma once
#include "server/engine_pool.h"   // InferenceEngine & 직접 include 불필요
#include <memory>
#include <string>

namespace llm_runtime {

class SseServer {
public:
    explicit SseServer(EnginePool & pool);   // InferenceEngine & → EnginePool &
    ~SseServer();
    SseServer(const SseServer &) = delete;
    SseServer & operator=(const SseServer &) = delete;

    void listen(const std::string & host, int port);
    void stop();

private:
    EnginePool & pool_;           // engine_ → pool_
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace llm_runtime
```

변경 사항: `InferenceEngine &` → `EnginePool &`, 멤버명 `engine_` → `pool_`. `inference_engine.h` 직접 include 제거 (`engine_pool.h`가 전이 포함).

---

### server/server.cpp (변경 부분)

**Impl 구조체:**
```cpp
struct SseServer::Impl {
    httplib::Server svr;
    // inference_mutex 제거 — 엔진 풀이 배타적 소유권 보장
};
```

**생성자:**
```cpp
SseServer::SseServer(EnginePool & pool)
    : pool_(pool), impl_(std::make_unique<Impl>()) {
    // ... 기존 핸들러 등록 로직 유지 ...
}
```

**`/generate` 핸들러:**
```cpp
impl_->svr.Post("/generate", [this](const httplib::Request & req, httplib::Response & res) {
    // JSON 파싱, prompt 검증, max_tokens 추출 (기존 유지)
    // ...

    // 엔진 체크아웃 시도 (non-blocking)
    auto lease = pool_.try_checkout();
    if (!lease.available()) {
        res.status = 503;
        res.set_content(
            "{\"error\":\"all inference workers are busy\"}",
            "application/json");
        return;
    }

    // SSE 헤더
    res.set_header("Cache-Control", "no-cache");
    res.set_header("X-Accel-Buffering", "no");

    res.set_chunked_content_provider(
        "text/event-stream",
        // lease를 이동 캡처 → 람다 소멸 시 자동 반환 (RAII)
        [lease = std::move(lease), prompt, max_tokens]
        (size_t, httplib::DataSink & sink) mutable {
            const auto start_time = std::chrono::steady_clock::now();
            bool timed_out = false;
            try {
                lease.engine().generate_stream(
                    prompt,
                    max_tokens,
                    [&sink, &start_time, &timed_out](std::string token) {
                        // 기존 timeout + sink.write 로직 유지
                    });
                // timed_out / done / error SSE 전송 유지
            } catch (const std::exception & ex) {
                // 기존 error SSE 전송 유지
            }
            sink.done();
            return true;
        });  // 람다 소멸 시 lease 소멸 → release() 호출
});
```

**변경 핵심:**
- `std::lock_guard<std::mutex> lock(impl_->inference_mutex)` 라인 완전 제거
- `engine_.generate_stream(...)` → `lease.engine().generate_stream(...)`
- 503 체크는 반드시 `std::move(lease)` 이전에 수행 (이동 후 `lease`는 빈 상태)
- 람다는 `mutable` 선언 → move-captured `lease` 접근 가능

---

### main.cpp (변경 부분)

**인수 파싱 변경:**

| 형태 | argc | 설명 |
|------|------|------|
| `./llm-runtime model.gguf` | 2 | CLI 모드 (무변경) |
| `./llm-runtime --serve port model` | 4 | 서버 모드, workers=1 (기존 호환) |
| `./llm-runtime --serve port model --workers N` | 6 | 서버 모드, workers=N |

```cpp
if (argc >= 4 && std::string(argv[1]) == "--serve") {
    const int port = std::stoi(argv[2]);  // 기존
    const std::string model_path = argv[3];

    int workers = 1;  // 기본값
    if (argc == 6 && std::string(argv[4]) == "--workers") {
        try { workers = std::stoi(argv[5]); }
        catch (...) {
            std::cerr << "error: invalid worker count\n";
            return 1;
        }
        if (workers < 1 || workers > 4) {
            std::cerr << "error: workers must be 1-4\n";
            return 1;
        }
    } else if (argc != 4) {
        std::cerr << "usage: llm-runtime <model.gguf>\n"
                  << "       llm-runtime --serve <port> <model.gguf> [--workers N]\n";
        return 1;
    }

    try {
        llm_runtime::EnginePool pool(model_path, workers);
        llm_runtime::SseServer server(pool);
        std::cerr << "listening on 0.0.0.0:" << port
                  << " with " << workers << " worker(s)\n";
        server.listen("0.0.0.0", port);
    } catch (const std::exception & ex) {
        std::cerr << "error: " << ex.what() << "\n";
        return 1;
    }
} else if (argc == 2) {
    // CLI 모드 — 무변경
}
```

---

### CMakeLists.txt (변경 부분)

```cmake
add_executable(llm-runtime
    main.cpp
    core/inference_engine.cpp
    bindings/llama_wrapper.cpp
    server/engine_pool.cpp   # 추가
    server/server.cpp
)
```

---

## Invariants

| # | 불변 조건 | 보장 메커니즘 |
|---|----------|-------------|
| 1 | 하나의 `InferenceEngine`은 동시에 하나의 요청만 사용 | `available_[i] = false` + mutex 보호 |
| 2 | `Lease` 소멸 시 항상 엔진 반환 (예외/취소/정상 모두) | RAII 소멸자 → `release()` |
| 3 | 풀 고갈 시 503, 블로킹 없음 | `try_checkout()` 즉시 반환 |
| 4 | 기존 타임아웃/취소/SSE 로직 완전 유지 | `generate_stream` 콜백 내부 무변경 |
| 5 | CLI 모드 (`./llm-runtime model.gguf`) 무변경 | `argc == 2` 분기 미수정 |
| 6 | `string_view` 퍼블릭 API 노출 금지 | 모든 퍼블릭 메서드 시그니처에 `const std::string &` 사용 |

---

## 503 Flow

```
클라이언트 요청 도착
        │
        ▼
pool_.try_checkout()
        │
   ┌────┴────┐
   │         │
available  고갈(모든 엔진 사용 중)
   │         │
   │         ▼
   │    res.status = 503
   │    body: {"error":"all inference workers are busy"}
   │    return  (즉시, 블로킹 없음)
   │
   ▼
lease.available() == true
SSE 스트리밍 시작
   │
   ▼
스트리밍 완료 / 타임아웃 / 예외
   │
   ▼
람다 소멸 → Lease 소멸 → release(index)
   │
   ▼
available_[index] = true  (다음 요청에서 재사용 가능)
```

---

## RAII Lease Lifecycle

```
                    EnginePool::try_checkout()
                            │
              ┌─────────────┴─────────────┐
              │                           │
         available_[i]==true         모두 false
              │                           │
    available_[i] = false           return Lease{}
    return Lease(this, i)          (pool_==nullptr)
              │
              ▼
        Lease 객체 생성
        pool_ = this, index_ = i
              │
              ▼
    [핸들러 람다로 std::move]
    (이동 후 원본 pool_=nullptr)
              │
              ▼
        람다 내부에서 사용
        lease.engine().generate_stream(...)
              │
              ▼
    요청 완료 / 예외 / 클라이언트 단절
              │
              ▼
    람다 소멸 (httplib 내부에서)
              │
              ▼
    ~Lease() 호출
    pool_ != nullptr → pool_->release(index_)
    pool_ = nullptr
              │
              ▼
    release(index):
      lock mutex_
      available_[index] = true
      unlock
              │
              ▼
    엔진 풀 복귀 완료
```

**이동 시맨틱 주의사항:**

- `std::move(lease)` 이후 원본 `lease.pool_ == nullptr` → `available()` 반드시 `std::move` 이전에 확인
- `Lease` 이동 생성자: 원본 `pool_` 무효화(nullptr), 새 객체가 소유권 단독 보유
- `Lease` 이동 대입: 기존 보유 엔진을 먼저 `release()` → 소유권 교체 → 이중 반환 방지
