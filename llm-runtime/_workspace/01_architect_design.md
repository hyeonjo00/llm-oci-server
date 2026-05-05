# STEP 7 설계 문서 — Thread-safe Logger & Observability 보완

작성일: 2026-05-02  
담당: Architect

---

## 1. 설계 결정

### A. Logger API 설계 → **Option 2: 헤더 전용 inline 함수**

**선택 이유:**
- `logger.cpp` 번들을 추가하면 CMake 수정이 필요하지만, 헤더 전용이면 `#include "server/logger.h"` 하나로 충분하다.
- 그러나 **mutex 인스턴스는 헤더에 `inline` 변수(C++17)로 선언**해야 ODR 위반 없이 단일 인스턴스를 보장한다.
- 외부 의존성 없음 조건을 가장 깔끔하게 충족한다.
- 성능 핫패스(per-token 콜백)에서는 로깅을 호출하지 않으므로 인라인 함수의 코드 크기 증가가 문제되지 않는다.
- 전역 singleton(Option 1)에 비해 헤더 전용 inline은 초기화 순서 문제(SIOF)가 없다 — mutex는 `inline` 정적 변수로 zero-initialization이 보장된다.
- 클래스 인스턴스(Option 3)는 cpp 파일이 필요해 CMake 변경을 수반하며, 간단한 로거 기능에 비해 과도하다.

**결론:** `server/logger.h` 단일 파일, `logger.cpp` 불필요, CMake 변경 없음.

---

### B. Pool request_id 연동 방식 → **Option A: `try_checkout(unsigned long long req_id)`**

**선택 이유:**
- Option B(server.cpp에서 직접 로그)는 checkout 성공 여부와 로그가 분리되어 코드가 더 복잡해진다. 특히 Lease 소멸자의 release 로그에 req_id를 포함하려면 어차피 Lease가 req_id를 알아야 한다.
- Option C(`set_request_id`)는 "체크아웃 후 별도 설정" 두 단계를 요구하며 실수 가능성이 있다.
- Option A는 checkout과 req_id 바인딩이 원자적(lock 내부)이고, Lease 소멸자(release)에서도 동일한 req_id를 자연스럽게 출력한다.
- `try_checkout()` 시그니처 변경은 호출 지점이 `server.cpp` 단 한 곳이므로 영향 범위가 최소화된다.
- EnginePool의 "exhausted" 경우도 req_id 포함 로그 출력이 가능해진다.

**결론:** `try_checkout(unsigned long long req_id)` 시그니처 추가, Lease에 `req_id_` 멤버 추가, `release(index, req_id)` 내부 시그니처 변경.

---

### C. 핫패스 로깅 → **per-token 콜백 내부 로깅 금지**

- timeout/cancel 플래그는 `bool timeout_logged_`, `bool cancel_logged_`로 guards.
- 콜백이 여러 번 호출되는 경우(generate_stream이 false 반환 후 재호출하는 버그 방어용 포함) 각 이벤트 로그는 1회만 출력.
- per-token 경로: `sink.write` 실패 시 `cancelled = true` 설정만 하고 로그 없음(콜백 밖에서 WARN 로그).

---

## 2. `server/logger.h` 전체 API

```cpp
// server/logger.h
#pragma once
#include <iostream>
#include <mutex>
#include <string>

namespace llm_runtime {
namespace detail {

// C++17 inline 변수: 번역 단위가 여럿이어도 단일 인스턴스 보장
inline std::mutex g_log_mutex;

inline void log_write(const char * level, const std::string & msg) {
    std::lock_guard<std::mutex> lk(g_log_mutex);
    std::cerr << '[' << level << "] " << msg << '\n';
}

} // namespace detail
} // namespace llm_runtime

// 공개 매크로 — 호출 지점이 단순하고, 빈 문자열 비용을 피할 수 있음
// 사용 예:
//   LOG_INFO("[req=" + std::to_string(req_id) + "] generate start");
//   LOG_INFO("[pool] checkout index=" + std::to_string(i) + " req=" + std::to_string(req_id));

#define LOG_INFO(msg)  ::llm_runtime::detail::log_write("INFO", (msg))
#define LOG_WARN(msg)  ::llm_runtime::detail::log_write("WARN", (msg))
#define LOG_ERROR(msg) ::llm_runtime::detail::log_write("ERROR", (msg))
```

**설계 노트:**
- 매크로를 선택한 이유: 호출 지점에서 `std::string` 연결이 조건 없이 실행되지만, 로거가 항상 ON인 이 프로젝트에서는 오버헤드가 없다. 향후 레벨 필터링이 필요해지면 매크로 내부에 조건 추가가 용이하다.
- `inline` 함수로도 구현 가능하나, 매크로는 `__FILE__`/`__LINE__` 확장 지점을 남겨둔다.
- namespace `detail` 분리로 `log_write`가 공개 API에 노출되지 않는다.

---

## 3. `logger.cpp` 구현 스케치

**`logger.cpp`는 생성하지 않는다.** 모든 구현이 `logger.h`에 `inline` 함수/변수로 포함된다. 이로써 CMakeLists.txt 변경도 불필요하다.

---

## 4. `engine_pool.h` 변경사항

```diff
--- a/server/engine_pool.h
+++ b/server/engine_pool.h
@@ -1,5 +1,6 @@
 #pragma once
 #include "core/inference_engine.h"
+#include "server/logger.h"
 #include <cstdint>
 #include <mutex>
 #include <string>
@@ -18,21 +19,26 @@ public:
     class Lease {
     public:
         Lease() = default;
         ~Lease();
         Lease(const Lease &) = delete;
         Lease & operator=(const Lease &) = delete;
         Lease(Lease &&) noexcept;
         Lease & operator=(Lease &&) noexcept;

         bool valid() const { return pool_ != nullptr; }
         InferenceEngine & engine();

     private:
         friend class EnginePool;
-        Lease(EnginePool * pool, std::size_t index);
+        Lease(EnginePool * pool, std::size_t index, unsigned long long req_id);
         EnginePool * pool_ = nullptr;
         std::size_t index_ = 0;
+        unsigned long long req_id_ = 0;
     };

-    Lease try_checkout();
+    // req_id=0 은 "ID 없음" 센티널 (pool exhausted 로그에도 사용)
+    Lease try_checkout(unsigned long long req_id = 0);

 private:
-    void release(std::size_t index);
+    void release(std::size_t index, unsigned long long req_id);

     std::vector<InferenceEngine> engines_;
     std::vector<std::uint8_t> available_;
     std::mutex mutex_;
 };
```

**변경 요약:**
| 항목 | 변경 전 | 변경 후 |
|------|---------|---------|
| `Lease` 생성자 | `(pool, index)` | `(pool, index, req_id)` |
| `Lease` 멤버 | `pool_`, `index_` | + `req_id_` |
| `try_checkout` | `()` | `(unsigned long long req_id = 0)` |
| `release` | `(index)` | `(index, req_id)` |
| include 추가 | — | `"server/logger.h"` |

---

## 5. `engine_pool.cpp` 변경사항

```diff
--- a/server/engine_pool.cpp
+++ b/server/engine_pool.cpp
@@ -1,6 +1,5 @@
 #include "server/engine_pool.h"
-
-#include <iostream>
+// logger.h 는 engine_pool.h 를 통해 이미 포함됨

 #include <cassert>
+#include <iostream>   // 제거 가능 — 직접 cerr 사용 없음
 #include <stdexcept>
@@ -18,30 +18,33 @@ EnginePool::EnginePool(const std::string & model_path, int count) {
     }
 }

-EnginePool::Lease EnginePool::try_checkout() {
+EnginePool::Lease EnginePool::try_checkout(unsigned long long req_id) {
     std::lock_guard<std::mutex> lock(mutex_);
     for (std::size_t i = 0; i < available_.size(); ++i) {
         if (available_[i]) {
             available_[i] = 0;
-            std::cerr << "[pool] checkout index=" << i << '\n';
-            return Lease(this, i);
+            LOG_INFO("[pool] checkout index=" + std::to_string(i)
+                     + " req=" + std::to_string(req_id));
+            return Lease(this, i, req_id);
         }
     }
-    std::cerr << "[pool] exhausted\n";
+    LOG_WARN("[pool] exhausted req=" + std::to_string(req_id));
     return Lease{};
 }

-void EnginePool::release(std::size_t index) {
+void EnginePool::release(std::size_t index, unsigned long long req_id) {
     std::lock_guard<std::mutex> lock(mutex_);
     assert(available_[index] == 0);
     available_[index] = 1;
-    std::cerr << "[pool] release index=" << index << '\n';
+    LOG_INFO("[pool] release index=" + std::to_string(index)
+             + " req=" + std::to_string(req_id));
 }

-EnginePool::Lease::Lease(EnginePool * pool, std::size_t index)
-    : pool_(pool), index_(index) {}
+EnginePool::Lease::Lease(EnginePool * pool, std::size_t index, unsigned long long req_id)
+    : pool_(pool), index_(index), req_id_(req_id) {}

 EnginePool::Lease::~Lease() {
     if (pool_ != nullptr) {
-        pool_->release(index_);
+        pool_->release(index_, req_id_);
     }
 }

 EnginePool::Lease::Lease(Lease && other) noexcept
-    : pool_(other.pool_), index_(other.index_) {
+    : pool_(other.pool_), index_(other.index_), req_id_(other.req_id_) {
     other.pool_ = nullptr;
 }

 EnginePool::Lease & EnginePool::Lease::operator=(Lease && other) noexcept {
     if (this != &other) {
         if (pool_ != nullptr) {
-            pool_->release(index_);
+            pool_->release(index_, req_id_);
         }
         pool_  = other.pool_;
         index_ = other.index_;
+        req_id_ = other.req_id_;
         other.pool_ = nullptr;
     }
     return *this;
 }
```

**변경 요약:**
- `std::cerr` 직접 사용 제거, `LOG_INFO`/`LOG_WARN` 매크로로 교체.
- `release(index)` → `release(index, req_id)`: Lease 소멸자가 저장된 `req_id_`를 전달.
- move 생성자/대입 연산자에 `req_id_` 복사/이전 추가.
- `<iostream>` include 제거 가능 (직접 `cerr` 사용이 없어짐).

---

## 6. `server.cpp` 변경사항 요약

### 6-1. include 추가

```diff
+#include "server/logger.h"
```

### 6-2. `try_checkout()` 호출 — req_id 전달

```diff
-        auto lease = pool_.try_checkout();
+        auto lease = pool_.try_checkout(req_id);
```

### 6-3. `[req=N] start` 로그 → LOG_INFO

```diff
-        std::cerr << "[req=" << req_id << "] start\n";
+        LOG_INFO("[req=" + std::to_string(req_id) + "] start");
```

### 6-4. 503 응답 시 WARN 로그 추가

```diff
         if (!lease.valid()) {
+            LOG_WARN("[req=" + std::to_string(req_id) + "] pool exhausted — 503");
             res.set_header("Retry-After", "2");
             res.status = 503;
```

### 6-5. 청크 콘텐츠 프로바이더 내부 — timeout/cancel 플래그 guards + LOG 교체

```diff
-                bool timed_out = false;
-                bool cancelled = false;
+                bool timed_out        = false;
+                bool timeout_logged   = false;   // 1회 보장 플래그
+                bool cancelled        = false;
+                bool cancel_logged    = false;    // 1회 보장 플래그
```

**per-token 콜백 내부:**
```diff
                     if (std::chrono::duration_cast<std::chrono::seconds>(elapsed)
                             .count() >= kTimeoutSeconds) {
                         timed_out = true;
-                        std::cerr << "[req=" << req_id << "] timeout\n";
+                        if (!timeout_logged) {
+                            LOG_WARN("[req=" + std::to_string(req_id) + "] timeout");
+                            timeout_logged = true;
+                        }
                         return false;
                     }
                     const std::string event = token_sse_event(token);
                     if (!sink.write(event.data(), event.size())) {
                         cancelled = true;
-                        std::cerr << "[req=" << req_id << "] cancelled\n";
+                        if (!cancel_logged) {
+                            LOG_WARN("[req=" + std::to_string(req_id) + "] client disconnected");
+                            cancel_logged = true;
+                        }
                         return false;
                     }
```

**콜백 종료 후 — `generate_stream` 반환 이후 분기:**
```diff
                     if (timed_out) {
                         const std::string timeout_event =
                             sse_event("error", {{"message", "timeout"}});
-                        sink.write(timeout_event.data(), timeout_event.size());
+                        if (!sink.write(timeout_event.data(), timeout_event.size())) {
+                            LOG_WARN("[req=" + std::to_string(req_id)
+                                     + "] sink.write failed (timeout SSE)");
+                        }
                     } else if (!cancelled) {
-                        std::cerr << "[req=" << req_id << "] done tokens=" << token_count << '\n';
+                        LOG_INFO("[req=" + std::to_string(req_id)
+                                 + "] done tokens=" + std::to_string(token_count));
                         const std::string done =
                             sse_event("done", nlohmann::json::object());
-                        sink.write(done.data(), done.size());
+                        if (!sink.write(done.data(), done.size())) {
+                            LOG_WARN("[req=" + std::to_string(req_id)
+                                     + "] sink.write failed (done SSE)");
+                        }
                     }
                 } catch (const std::exception & ex) {
+                    LOG_ERROR("[req=" + std::to_string(req_id)
+                              + "] exception: " + ex.what());
                     const std::string err =
                         sse_event("error", {{"message", ex.what()}});
-                    sink.write(err.data(), err.size());
+                    if (!sink.write(err.data(), err.size())) {
+                        LOG_WARN("[req=" + std::to_string(req_id)
+                                 + "] sink.write failed (error SSE)");
+                    }
                 }
```

**`generate start` 로그:**
```diff
-                std::cerr << "[req=" << req_id << "] generate start\n";
+                LOG_INFO("[req=" + std::to_string(req_id) + "] generate start");
```

### 6-6. 변경 위치 전체 요약

| 위치 | 변경 내용 |
|------|----------|
| include 섹션 | `logger.h` 추가 |
| `req_id` 할당 직후 | `cerr` → `LOG_INFO` |
| `!lease.valid()` 분기 | `LOG_WARN` 추가 |
| 청크 콜백 지역 변수 | `timeout_logged`, `cancel_logged` 추가 |
| per-token 콜백: timeout 분기 | `cerr` → `LOG_WARN` + flag guard |
| per-token 콜백: sink.write 실패 | `cerr` → `LOG_WARN` + flag guard |
| `generate start` | `cerr` → `LOG_INFO` |
| `timed_out` 분기: timeout SSE write | `sink.write` 결과 검사 + `LOG_WARN` |
| `done` 분기 | `cerr` → `LOG_INFO`, `sink.write` 결과 검사 + `LOG_WARN` |
| `catch` 블록 | `LOG_ERROR` 추가, `sink.write` 결과 검사 + `LOG_WARN` |

---

## 7. `main.cpp` 변경사항

### 7-1. include 추가

```diff
+#include "server/logger.h"
```

### 7-2. 시작 로그 — cerr → LOG_INFO + 항목 추가

```diff
-        std::cerr << "[server] workers=" << workers << '\n';
-        std::cerr << "[server] model=" << argv[3] << '\n';
-        std::cerr << "[server] max_tokens_limit=1024\n";
-        std::cerr << "[server] prompt_limit=32768 bytes\n";
-        std::cerr << "[server] listening on 0.0.0.0:" << port << '\n';
+        LOG_INFO("[server] workers=" + std::to_string(workers));
+        LOG_INFO("[server] model=" + std::string(argv[3]));
+        LOG_INFO("[server] max_tokens_limit=1024");
+        LOG_INFO("[server] prompt_limit=32768 bytes");
+        LOG_INFO("[server] timeout_seconds=30");
+        LOG_INFO("[server] retry_after_seconds=2");
+        LOG_INFO("[server] NOTE: slow clients occupy a worker until timeout");
+        LOG_INFO("[server] listening on 0.0.0.0:" + std::to_string(port));
```

**변경 이유:**
- `kTimeoutSeconds`와 `Retry-After: 2`는 `server.cpp` 내 상수이므로 `main.cpp`에서 하드코딩 반복이 발생한다. 추후 상수를 공유 헤더로 이동하면 일치시킬 수 있으나, STEP 7 범위에서는 현재 상수값을 문서화 목적으로 명시한다.
- 로그 순서: workers/model → limits → 운영 힌트 → listening (마지막이 "준비 완료" 시그널).

---

## 8. `CMakeLists.txt` 변경사항

**변경 없음.**

`logger.h`가 헤더 전용(`inline` 함수 + `inline` 변수)이므로 별도 `.cpp` 파일이 존재하지 않는다. CMake 소스 목록에 추가할 항목이 없다.

---

## 9. 샘플 로그 출력 — 요청 하나의 전체 lifecycle

### 정상 완료 케이스 (req=42, index=1)

```
[INFO] [server] workers=2
[INFO] [server] model=/models/llama3.gguf
[INFO] [server] max_tokens_limit=1024
[INFO] [server] prompt_limit=32768 bytes
[INFO] [server] timeout_seconds=30
[INFO] [server] retry_after_seconds=2
[INFO] [server] NOTE: slow clients occupy a worker until timeout
[INFO] [server] listening on 0.0.0.0:8080
[INFO] [req=42] start
[INFO] [pool] checkout index=1 req=42
[INFO] [req=42] generate start
[INFO] [req=42] done tokens=137
[INFO] [pool] release index=1 req=42
```

### 클라이언트 끊김 케이스 (req=43, index=0)

```
[INFO] [req=43] start
[INFO] [pool] checkout index=0 req=43
[INFO] [req=43] generate start
[WARN] [req=43] client disconnected
[INFO] [pool] release index=0 req=43
```

### 타임아웃 케이스 (req=44, index=1) — done SSE write 실패 포함

```
[INFO] [req=44] start
[INFO] [pool] checkout index=1 req=44
[INFO] [req=44] generate start
[WARN] [req=44] timeout
[WARN] [req=44] sink.write failed (timeout SSE)
[INFO] [pool] release index=1 req=44
```

### 풀 소진 케이스 (req=45, 모든 워커 사용 중)

```
[INFO] [req=45] start
[WARN] [pool] exhausted req=45
[WARN] [req=45] pool exhausted — 503
```

### 예외 케이스 (req=46, engine 내부 오류)

```
[INFO] [req=46] start
[INFO] [pool] checkout index=0 req=46
[INFO] [req=46] generate start
[ERROR] [req=46] exception: llama_decode failed: -1
[WARN] [req=46] sink.write failed (error SSE)
[INFO] [pool] release index=0 req=46
```

---

## 10. 잔존 제한사항 목록

| # | 제한사항 | 사유 / 비고 |
|---|---------|------------|
| 1 | **로그 레벨 런타임 필터링 없음** | `LOG_INFO`는 항상 출력된다. 향후 환경변수 `LLM_LOG_LEVEL` 지원 여지를 남김. |
| 2 | **per-token 콜백 내 로깅 없음** | 설계 결정 C에 따라 의도적 생략. 토큰 처리 속도에 직결되는 핫패스이므로 변경하지 않는다. |
| 3 | **`kTimeoutSeconds`, `kRetryAfterSeconds` 상수가 `server.cpp` 내부에만 존재** | `main.cpp`의 시작 로그에 하드코딩 값(30, 2)을 문자열로 출력한다. 공유 상수 헤더로 이동은 다음 STEP에서 수행 가능. |
| 4 | **`req_id=0` 센티널** | `try_checkout(0)`은 ID 없이 호출하는 경우(미래 CLI 경로 등)를 위한 기본값. 로그에 `req=0`이 출력될 수 있으나 혼란의 소지가 있다. 향후 `std::optional<unsigned long long>`으로 교체 가능. |
| 5 | **sink.write 실패 후 `cancelled` 플래그 미설정** | timeout SSE / done SSE / error SSE write 실패는 이미 콜백 루프가 종료된 시점이므로 `cancelled` 플래그와 무관하다. WARN 로그만 출력하는 best-effort 처리로 충분하다. |
| 6 | **EnginePool exhausted WARN이 두 곳에서 출력됨** | `engine_pool.cpp`의 `LOG_WARN("[pool] exhausted ...")` 와 `server.cpp`의 `LOG_WARN("[req=N] pool exhausted — 503")`이 각각 출력된다. 중복처럼 보이나 pool 관점 vs 요청 관점으로 구분된 정보이므로 의도적 유지. |
| 7 | **멀티스레드 환경에서 로그 라인 순서** | mutex로 라인 단위 직렬화는 보장되지만, 여러 요청의 로그가 시간 순서와 다르게 섞일 수 있다. 타임스탬프 추가는 STEP 7 범위 외. |
| 8 | **`<iostream>` 헤더 server.cpp에서 직접 사용 제거 여부** | `server.cpp`가 `logger.h`를 통해 `<iostream>`을 간접 포함하므로 `#include <iostream>`을 제거해도 컴파일된다. 그러나 명시적 include 정책을 유지하려면 그대로 둘 수 있다. 실질적 동작 차이 없음. |
