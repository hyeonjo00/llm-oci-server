# STEP 7 Implementer Notes

작성일: 2026-05-02
담당: Implementer

---

## 수정된 파일 목록

| # | 파일 | 변경 종류 |
|---|------|----------|
| 1 | `server/logger.h` | **신규 생성** |
| 2 | `server/engine_pool.h` | 수정 |
| 3 | `server/engine_pool.cpp` | 수정 |
| 4 | `server/server.cpp` | 수정 |
| 5 | `main.cpp` | 수정 |
| 6 | `CMakeLists.txt` | 변경 없음 (설계대로) |

---

## 파일별 주요 변경사항

### 1. `server/logger.h` (신규)

- `namespace llm_runtime::detail`에 `inline std::mutex g_log_mutex` 선언 (C++17 inline 변수, ODR 보장)
- `inline void log_write(const char * level, const std::string & msg)` 구현 — `lock_guard`로 mutex 획득 후 `cerr` 출력
- `LOG_INFO`, `LOG_WARN`, `LOG_ERROR` 매크로 정의 (`::llm_runtime::detail::log_write` 호출)

### 2. `server/engine_pool.h`

- `#include "server/logger.h"` 추가 (`core/inference_engine.h` 다음)
- `Lease` private 생성자: `(EnginePool*, std::size_t)` → `(EnginePool*, std::size_t, unsigned long long)`
- `Lease` private 멤버: `unsigned long long req_id_ = 0` 추가
- `try_checkout()` → `try_checkout(unsigned long long req_id = 0)` (기본값 0으로 하위 호환)
- `release(std::size_t)` → `release(std::size_t, unsigned long long)` (private)

### 3. `server/engine_pool.cpp`

- `#include <iostream>` 제거 (logger.h가 iostream 포함)
- `// logger.h 는 engine_pool.h 를 통해 이미 포함됨` 주석 추가
- `try_checkout(unsigned long long req_id)`:
  - `available_[i] = 0` 후 `LOG_INFO("[pool] checkout index=... req=...")`
  - 소진 시 `LOG_WARN("[pool] exhausted req=...")`
  - `return Lease(this, i, req_id)` (req_id 전달)
- `release(std::size_t index, unsigned long long req_id)`:
  - `LOG_INFO("[pool] release index=... req=...")`
- `Lease(pool, index, req_id)` 생성자: `req_id_(req_id)` 초기화 추가
- `~Lease()`: `pool_->release(index_, req_id_)` 호출
- move 생성자: `: ..., req_id_(other.req_id_)` 추가
- move 대입 연산자: `req_id_ = other.req_id_` 추가, `pool_->release(index_, req_id_)` 호출

### 4. `server/server.cpp`

- `#include "server/logger.h"` 추가
- `#include <iostream>` 제거 (logger.h가 간접 포함)
- `req_id` 할당 직후: `std::cerr` → `LOG_INFO("[req=N] start")`
- `pool_.try_checkout()` → `pool_.try_checkout(req_id)`
- `!lease.valid()` 분기: `LOG_WARN("[req=N] pool exhausted — 503")` 추가
- 청크 콜백 지역변수: `timeout_logged = false`, `cancel_logged = false` 추가
- generate_stream 콜백 캡처 목록: `&timeout_logged`, `&cancel_logged` 추가
- per-token 콜백 timeout 분기: `std::cerr` → `LOG_WARN` + `timeout_logged` flag guard (1회 출력 보장)
- per-token 콜백 sink.write 실패 분기: `std::cerr "[req=N] cancelled"` → `LOG_WARN "[req=N] client disconnected"` + `cancel_logged` flag guard
- `generate start` 로그: `std::cerr` → `LOG_INFO`
- timed_out 분기의 `sink.write`: 반환값 검사 추가 + 실패 시 `LOG_WARN("[req=N] sink.write failed (timeout SSE)")`
- done 분기: `std::cerr` → `LOG_INFO("[req=N] done tokens=N")`, `sink.write` 반환값 검사 + 실패 시 `LOG_WARN("[req=N] sink.write failed (done SSE)")`
- catch 블록: `LOG_ERROR("[req=N] exception: ...")` 추가, `sink.write` 반환값 검사 + 실패 시 `LOG_WARN("[req=N] sink.write failed (error SSE)")`

### 5. `main.cpp`

- `#include "server/logger.h"` 추가
- 서버 모드 시작 로그 5줄(cerr)을 LOG_INFO 8줄로 교체:
  - `[server] workers=N`
  - `[server] model=<path>`
  - `[server] max_tokens_limit=1024`
  - `[server] prompt_limit=32768 bytes`
  - `[server] timeout_seconds=30` (신규)
  - `[server] retry_after_seconds=2` (신규)
  - `[server] NOTE: slow clients occupy a worker until timeout` (신규)
  - `[server] listening on 0.0.0.0:N`
- `<iostream>`은 CLI 모드의 `std::cerr`/`std::cout` 사용이 남아있으므로 유지

---

## 설계 문서와의 차이

### 차이 없음 — 설계 문서를 그대로 구현

모든 항목이 설계 문서(01_architect_design.md) 섹션 2~7에 명시된 대로 구현되었다.

### 참고 사항

1. **`main.cpp`의 `<iostream>` 유지**: 설계 문서 섹션 8(제한사항 #8)에서 언급했듯, CLI 모드에서 `std::cerr`(error 출력)과 `std::cout`(토큰 출력)을 직접 사용하므로 `<iostream>`을 제거하지 않았다. logger.h가 간접 포함하더라도 명시적 include 유지.

2. **`server/server.cpp`의 `<iostream>` 제거**: server.cpp는 logger.h 추가 후 `<iostream>`의 직접 사용이 없어졌으므로 제거했다.

3. **`engine_pool.cpp` `<iostream>` 제거**: 마찬가지로 직접 cerr 사용이 없어졌으므로 제거했다.
