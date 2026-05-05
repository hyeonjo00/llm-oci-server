# Implementer Notes: Multi-Engine Pool (STEP 5)

## 수정/신규 파일

| 파일 | 상태 |
|------|------|
| `server/engine_pool.h` | 신규 |
| `server/engine_pool.cpp` | 신규 |
| `server/server.h` | 수정 |
| `server/server.cpp` | 수정 (전면 재작성) |
| `main.cpp` | 수정 |
| `CMakeLists.txt` | 수정 |
| `core/inference_engine.*` | 미수정 |
| `bindings/llama_wrapper.cpp` | 미수정 |

## 핵심 변경 내용

### engine_pool.h / engine_pool.cpp
- `EnginePool`: `engines_` (vector<InferenceEngine>), `available_` (vector<bool>), `mutex_`
- `Lease`: RAII 핸들. 소멸 시 `release(index_)` 호출. 이동 가능, 복사 불가
- `try_checkout()`: mutex 보유 중 O(N) 탐색, non-blocking. 고갈 시 빈 Lease 반환
- 이동 대입 연산자: 기존 보유 엔진 먼저 `release()` 후 소유권 교체 (이중 반환 방지)

### server/server.h
- `InferenceEngine &` → `EnginePool &`
- `engine_` → `pool_`
- include: `engine_pool.h` (inference_engine.h 직접 include 불필요)

### server/server.cpp
- `struct Impl`에서 `inference_mutex` 제거
- `#include <mutex>` 제거 (mutex가 engine_pool.cpp로 이동)
- 503 체크: `pool_.try_checkout()` 후 `!lease.available()` 이면 즉시 반환
- 람다 캡처: `[lease = std::move(lease), prompt, max_tokens]` + `mutable`
- `engine_.generate_stream(...)` → `lease.engine().generate_stream(...)`
- 기존 타임아웃/취소/SSE 로직 완전 유지

### main.cpp
- `argc >= 4` 조건으로 변경 (기존 `== 4`)
- `--workers N` 선택적 파싱: `argc == 6 && argv[4] == "--workers"`
- `EnginePool pool(argv[3], workers)` + `SseServer server(pool)` 사용
- CLI 모드 (`argc == 2`) 완전 유지
- `#include "server/engine_pool.h"` 추가

### CMakeLists.txt
- `server/engine_pool.cpp` 빌드 대상 추가

## 설계 문서와의 차이

없음. 설계를 그대로 따랐다.

## 주요 판단

- `available_` 검사 후 `available_[i] = false`까지 mutex를 보유 (TOCTOU 방지)
- `Lease` 이동 후 원본 `pool_ = nullptr` → `available()` 반드시 이동 전에 확인해야 함 (server.cpp에서 준수)
- `Lease` 소멸자는 noexcept (묵시적) — `release()`가 예외 없이 mutex lock/unlock만 수행하므로 안전
