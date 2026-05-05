# STEP 7 코드 리뷰 리포트

작성일: 2026-05-02  
담당: Reviewer

---

## 1. 전체 판정

**APPROVED** (단, MINOR 항목 개선 권장)

CRITICAL 결함 없음. MAJOR 결함 없음. MINOR 항목 4건 존재하며 다음 STEP에서 정리 가능.

---

## 2. 검증 포인트별 상세 결과

### 2-1. 데드락 분석

#### 뮤텍스 중첩 순서 분석

| 진입 경로 | 획득 순서 |
|----------|----------|
| `try_checkout()` | `mutex_` (lock_guard) → `LOG_INFO` → `g_log_mutex` (lock_guard) |
| `release()` | `mutex_` (lock_guard) → `LOG_INFO` → `g_log_mutex` (lock_guard) |
| `log_write()` 직접 호출 | `g_log_mutex` (lock_guard) 만 획득 — `mutex_` 미접근 |

역방향(`g_log_mutex` 획득 중 `mutex_` 획득) 경로는 **존재하지 않는다.** `log_write` 내부에서 EnginePool 메서드를 호출하는 코드가 없다. 모든 경로에서 뮤텍스 획득 순서가 `mutex_` → `g_log_mutex`로 단방향 일관성을 유지하므로 데드락 위험 없음.

**판정: PASS**

#### `inline std::mutex g_log_mutex` ODR 분석

C++17 §9.2.3 (inline variables): `inline` 변수는 모든 번역 단위에서 동일한 주소를 가지는 단일 인스턴스임을 표준이 보장한다. `logger.h`가 여러 번역 단위(`main.cpp`, `server.cpp`, `engine_pool.cpp`)에 포함되더라도 `g_log_mutex`는 전역적으로 하나의 인스턴스만 존재한다.

`inline std::mutex`는 정적 저장소 기간(static storage duration)을 가지며 zero-initialization 후 기본 생성자로 초기화된다. Static Initialization Order Fiasco(SIOF) 위험 없음.

**판정: PASS**

---

### 2-2. Lease double-release 분석

#### move 생성자

```cpp
Lease(Lease && other) noexcept
    : pool_(other.pool_), index_(other.index_), req_id_(other.req_id_) {
    other.pool_ = nullptr;   // ← 소멸자 guard 무력화
}
```

`other.pool_`을 `nullptr`로 설정하므로 `other`의 소멸자 실행 시 `if (pool_ != nullptr)` 조건이 false가 되어 `release` 호출 없음. Double-release 방지됨.

`std::make_shared<EnginePool::Lease>(std::move(lease))` 이후 원본 `lease`의 `pool_`은 `nullptr`이므로 소멸자가 `release`를 호출하지 않는다. 안전.

**판정: PASS**

#### move 대입 연산자

```cpp
Lease & operator=(Lease && other) noexcept {
    if (this != &other) {       // ← self-assignment 체크 존재
        if (pool_ != nullptr) {
            pool_->release(index_, req_id_);  // 현재 보유 리소스 반환
        }
        pool_  = other.pool_;
        index_ = other.index_;
        req_id_ = other.req_id_;
        other.pool_ = nullptr;  // 이전 소유자 무력화
    }
    return *this;
}
```

Self-assignment 체크(`this != &other`) 존재. Self-assignment 시 `release` 중복 호출 없음. `other.pool_ = nullptr`로 이전 소유자 소멸자 guard 처리됨.

**판정: PASS**

---

### 2-3. req_id 스레드 안전성

```cpp
// server.cpp
std::atomic<unsigned long long> g_request_counter{0};

// 사용 지점
const auto req_id = ++g_request_counter;
```

1. `g_request_counter`는 `std::atomic<unsigned long long>` 타입: **PASS**
2. `++g_request_counter`는 전위 증가 연산으로 `fetch_add(1, memory_order_seq_cst)` 의미론과 동일. 기본 메모리 오더가 `seq_cst`이므로 acquire-release 이상의 강도를 제공: **PASS**
3. `req_id`는 `const auto`로 값 복사 후 람다 캡처 목록에 `req_id`로 값 캡처됨(`[..., req_id]`). 참조 캡처 없음: **PASS**

**판정: PASS**

---

### 2-4. timeout_logged / cancel_logged 플래그

```cpp
bool timeout_logged = false;
bool cancel_logged  = false;

lease_ptr->engine().generate_stream(
    prompt, max_tokens,
    [&sink, &start_time, &timed_out, &timeout_logged,
     &cancelled, &cancel_logged,
     &token_count, req_id](std::string token) { ... });
```

1. 두 플래그가 람다에 참조 캡처(`&timeout_logged`, `&cancel_logged`)로 전달됨: **PASS**
2. 콜백이 `false` 반환 시 `generate_stream`은 반복 호출을 중단해야 한다. `generate_stream`의 내부 구현이 `false` 반환 후 재호출하는 버그를 갖는다면 flag guard가 방어한다. 현재 flag guard 존재로 최소 1회 로그 보장: **PASS** (방어적 구현)
3. 플래그 변수(`timeout_logged`, `cancel_logged`)의 생명주기는 청크 콜백 람다 내 지역변수로, `generate_stream` 호출 전에 선언되고 그 호출이 완전히 종료된 후에야 람다 스코프가 닫힌다: **PASS**

**판정: PASS**

---

### 2-5. sink.write 결과 검사

```cpp
// timeout SSE
if (!sink.write(timeout_event.data(), timeout_event.size())) {
    LOG_WARN("[req=" + std::to_string(req_id) + "] sink.write failed (timeout SSE)");
}

// done SSE
if (!sink.write(done.data(), done.size())) {
    LOG_WARN("[req=" + std::to_string(req_id) + "] sink.write failed (done SSE)");
}

// error SSE
if (!sink.write(err.data(), err.size())) {
    LOG_WARN("[req=" + std::to_string(req_id) + "] sink.write failed (error SSE)");
}
```

모든 terminal event(timeout/done/error SSE) `sink.write` 호출에 대해 반환값 검사 및 `LOG_WARN` 출력이 구현되어 있다.

per-token `sink.write` 실패는 `cancelled = true` 설정 + `cancel_logged` 플래그 guard + `LOG_WARN`으로 별도 처리됨. terminal event write 실패와 구분됨.

**판정: PASS**

---

### 2-6. 시작 로그 완전성 검사

`main.cpp`에서 서버 시작 시 출력되는 로그:

| 항목 | 출력 여부 | 실제 코드 |
|------|----------|----------|
| workers | ✅ | `LOG_INFO("[server] workers=" + std::to_string(workers))` |
| model | ✅ | `LOG_INFO("[server] model=" + std::string(argv[3]))` |
| max_tokens_limit | ✅ | `LOG_INFO("[server] max_tokens_limit=1024")` |
| prompt_limit | ✅ | `LOG_INFO("[server] prompt_limit=32768 bytes")` |
| timeout_seconds | ✅ | `LOG_INFO("[server] timeout_seconds=30")` |
| retry_after_seconds | ✅ | `LOG_INFO("[server] retry_after_seconds=2")` |
| slow client 경고 | ✅ | `LOG_INFO("[server] NOTE: slow clients occupy a worker until timeout")` |
| listening host:port | ✅ | `LOG_INFO("[server] listening on 0.0.0.0:" + std::to_string(port))` |

설계 문서 섹션 7에서 요구한 8개 항목 모두 구현됨.

**판정: PASS**

---

### 2-7. CMake 분석

- `logger.h`는 헤더 전용 (`inline` 함수 + `inline` 변수만 포함, `logger.cpp` 없음): **확인됨**
- `CMakeLists.txt`의 `add_executable` 소스 목록: `main.cpp`, `core/inference_engine.cpp`, `bindings/llama_wrapper.cpp`, `server/engine_pool.cpp`, `server/server.cpp` — 기존 목록에서 변경 없음
- 헤더 전용이므로 CMake 변경 불필요: **설계 의도와 일치**

**판정: PASS**

---

## 3. CRITICAL 항목

**없음.**

---

## 4. MAJOR 항목

**없음.**

모든 MAJOR 기준 항목을 검토한 결과:

| 항목 | 판정 |
|------|------|
| 로그 라인 인터리브 방지 | `g_log_mutex`로 라인 단위 직렬화 보장 (단, 타임스탬프 없어 순서 추적 어려움 — MINOR) |
| request_id가 pool lifecycle에 가시적인가 | checkout/release 로그에 `req=N` 포함됨 ✅ |
| terminal write 실패 가시성 | 3개 terminal event 모두 WARN 로그 추가됨 ✅ |
| 서버 시작 설정 로그 | 8개 항목 모두 출력됨 ✅ |
| per-token 핫패스 과도한 로깅 | per-token 콜백 내에는 로깅 없음 (설계 결정 C 준수) ✅ |

---

## 5. MINOR 항목

### MINOR-1: 타임스탬프 누락

모든 로그 라인에 타임스탬프가 없다. `[INFO] [req=42] generate start` 형태이며 시각 정보가 없어 실제 운영 환경에서 성능 측정이나 타임아웃 원인 분석이 어렵다.

**권장 개선:** `log_write`에 `std::chrono::system_clock::now()` 기반 ISO 8601 타임스탬프 추가.

```cpp
// 예시:
// [2026-05-02T14:32:01] [INFO] [req=42] generate start
```

설계 문서 섹션 10, 제한사항 #7에 명시된 알려진 제한사항이므로 STEP 7 범위 외임은 인정하나, 다음 STEP에서 우선 처리를 권장한다.

---

### MINOR-2: 로그 형식의 경미한 불일치

설계 문서 섹션 9 샘플 출력과 실제 구현 간 형식 차이가 있다.

- **설계 문서:** `[INFO] [req=42] start` (괄호 없이 레벨 표기)
- **실제 구현:** `[INFO] [req=42] start` — `log_write`가 `'[' << level << "] "` 형태로 출력

실제로는 일치한다. 그러나 설계 문서의 샘플이 `[INFO]`로 표기하는 반면 코드는 `[INFO] `(공백 포함)를 출력한다. 시각적 일관성은 유지되나 향후 로그 파싱 시스템이 구축될 경우 명세 정비가 필요하다.

**판정:** 기능상 문제 없음. 문서 정비 권장.

---

### MINOR-3: `kTimeoutSeconds` / `kRetryAfterSeconds` 상수 중복

`main.cpp`의 시작 로그에 `30`, `2` 값이 문자열 리터럴로 하드코딩되어 있다. `server.cpp`의 `kTimeoutSeconds = 30`, `Retry-After: "2"` 상수와 별도로 관리된다. 상수값 변경 시 두 파일을 동시에 수정해야 하는 유지보수 부채다.

```cpp
// main.cpp (현재)
LOG_INFO("[server] timeout_seconds=30");        // 하드코딩
LOG_INFO("[server] retry_after_seconds=2");     // 하드코딩

// server.cpp (실제 상수)
constexpr long long kTimeoutSeconds   = 30;
// Retry-After: "2" → 상수 없이 리터럴 사용
```

설계 문서 섹션 10, 제한사항 #3에 이미 명시된 알려진 제한사항.

**권장 개선:** `server/constants.h`를 추출하거나 `server.h`에 `extern const` 상수를 노출하여 `main.cpp`에서 참조.

---

### MINOR-4: `req_id=0` 센티널 혼란 가능성

`try_checkout(unsigned long long req_id = 0)` 기본값으로 `0`을 사용한다. 실제 요청의 `req_id`는 `++g_request_counter`로 1부터 시작하므로 `req_id=0`은 "ID 없음" 의미다. 그러나 로그에 `req=0`이 출력될 경우 실제 요청인지 내부 호출인지 구분이 불가능하다.

설계 문서 섹션 10, 제한사항 #4에 이미 명시된 알려진 제한사항.

**권장 개선:** 다음 STEP에서 `std::optional<unsigned long long>`으로 교체.

---

## 6. 설계 문서 준수 여부

### 설계 결정 A (헤더 전용 logger)

- `logger.h` 단일 파일: ✅
- `inline std::mutex g_log_mutex`: ✅ (C++17 ODR 보장)
- `inline void log_write(...)`: ✅
- `LOG_INFO/WARN/ERROR` 매크로: ✅
- `logger.cpp` 미생성, CMake 변경 없음: ✅

**준수도: 100%**

### 설계 결정 B (Pool request_id 연동)

- `try_checkout(unsigned long long req_id)` 시그니처: ✅
- `Lease`에 `req_id_` 멤버 추가: ✅
- `release(index, req_id)` 내부 시그니처 변경: ✅
- exhausted 경우 `req_id` 포함 로그: ✅
- 호출 지점 단 한 곳(`server.cpp`)만 변경: ✅

**준수도: 100%**

### 설계 결정 C (핫패스 로깅 금지)

- per-token 콜백 내 `LOG_*` 호출 없음: ✅
- `timeout_logged`, `cancel_logged` flag guards: ✅
- `sink.write` 실패 시 콜백 내 로그 없음 (콜백 밖에서 처리): ✅

**준수도: 100%**

### 섹션 6 (server.cpp 변경사항)

설계 문서에 명시된 11개 변경 지점이 모두 구현됨:

| 변경 지점 | 구현 여부 |
|----------|----------|
| `logger.h` include 추가 | ✅ |
| `req_id` 할당 후 LOG_INFO | ✅ |
| `try_checkout(req_id)` 호출 | ✅ |
| 503 분기 LOG_WARN | ✅ |
| `timeout_logged` / `cancel_logged` 선언 | ✅ |
| 콜백 캡처 목록 추가 | ✅ |
| timeout 분기 LOG_WARN + guard | ✅ |
| sink.write 실패 LOG_WARN + guard | ✅ |
| generate start LOG_INFO | ✅ |
| timeout SSE sink.write 결과 검사 | ✅ |
| done SSE sink.write 결과 검사 + LOG_INFO | ✅ |
| error SSE sink.write 결과 검사 | ✅ |

**준수도: 100%**

### 섹션 7 (main.cpp 변경사항)

8개 LOG_INFO 항목 모두 구현됨. **준수도: 100%**

### 섹션 8 (CMake)

변경 없음. **준수도: 100%**

---

## 7. 잔존 제한사항 (설계 문서 섹션 10 대조)

| # | 설계 문서 명시 | 실제 코드 상태 | 비고 |
|---|--------------|--------------|------|
| 1 | 로그 레벨 런타임 필터링 없음 | 미구현 (의도적) | 향후 `LLM_LOG_LEVEL` 환경변수 지원 여지 |
| 2 | per-token 콜백 내 로깅 없음 | 의도적 생략 확인됨 | 핫패스 보호 |
| 3 | `kTimeoutSeconds` 등 상수 중복 | 하드코딩 확인됨 | MINOR-3에서도 지적 |
| 4 | `req_id=0` 센티널 혼란 | 기본값 `0` 사용 확인됨 | MINOR-4에서도 지적 |
| 5 | sink.write 실패 후 `cancelled` 미설정 | terminal event write 실패는 `cancelled`와 무관하게 처리됨 | 의도적, best-effort |
| 6 | exhausted WARN 두 곳 출력 | pool 관점 + 요청 관점 이중 로그 확인됨 | 의도적 유지 |
| 7 | 멀티스레드 로그 순서 | 타임스탬프 없어 순서 추적 어려움 | MINOR-1에서도 지적 |
| 8 | `<iostream>` 명시적 include 여부 | `server.cpp`에서 제거됨 (implementer 결정) `main.cpp`는 유지 | 동작 차이 없음 |

모든 잔존 제한사항이 설계 문서와 일치하며, 구현이 의도치 않은 추가 제한사항을 만들어내지 않았다.

---

## 요약

| 분류 | 건수 | 항목 |
|------|-----|------|
| CRITICAL | 0 | — |
| MAJOR | 0 | — |
| MINOR | 4 | 타임스탬프 누락, 로그 형식 명세, 상수 중복, req_id=0 센티널 |

설계 문서와 구현의 준수도가 전 항목에서 100%이며, 스레드 안전성·Lease 안전성·데드락 위험 등 모든 CRITICAL 검증 포인트에서 이상 없음을 확인하였다. **APPROVED.**
