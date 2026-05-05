# Implementer Notes: max_tokens + Timeout + Prompt Validation

## 수정된 파일

| 파일 | 상태 |
|------|------|
| `core/inference_engine.h` | 수정 완료 (에이전트) |
| `core/inference_engine.cpp` | 수정 완료 |
| `server/server.cpp` | 수정 완료 |
| `main.cpp` | 수정 완료 |
| `bindings/llama_wrapper.cpp` | 미수정 (설계 의도대로) |
| `server/server.h` | 미수정 (public API 변경 없음) |

## 파일별 변경 내용

### core/inference_engine.h
- `generate_stream` 시그니처에 `int max_tokens` 파라미터 추가 (두 번째 인자)
- default 값 없음 — 모든 호출자가 명시적으로 전달

### core/inference_engine.cpp
- `kDefaultMaxNewTokens = 256` 상수 제거
- `generate_stream` 시그니처 업데이트
- 진입부에 `if (max_tokens <= 0) throw std::invalid_argument(...)` 방어적 검사 추가
- `llmr_llama_generate` 호출 시 `max_tokens` 전달

### server/server.cpp
- `#include <chrono>` 추가
- 익명 namespace에 4개 상수 추가:
  - `kDefaultMaxTokens = 256`
  - `kMaxTokensLimit = 1024`
  - `kMaxPromptBytes = 32768`
  - `kTimeoutSeconds = 30`
- prompt 길이 검증 (> 32KB → 400) 추가
- `max_tokens` JSON 추출 + 검증 (없으면 256, > 1024 클램프, ≤ 0 거부)
- 청크 프로바이더 람다에 `max_tokens` 캡처 추가
- `start_time`, `timed_out` 변수 추가
- 토큰 콜백에 타임아웃 체크 (경과 ≥ 30s → timed_out=true, return false)
- 생성 완료 후 `timed_out`이면 SSE error 이벤트 전송 (best-effort)
- `engine_.generate_stream(prompt, max_tokens, callback)` 호출

### main.cpp
- `constexpr int kCliMaxTokens = 256` 로컬 상수 추가
- `engine.generate_stream(prompt, kCliMaxTokens, callback)` 호출

## 설계 문서와의 차이

없음. 설계 문서를 그대로 따랐다.

## 주요 판단

- **타임아웃 체크 위치**: 콜백 진입부에서 sink.write 이전에 수행 → 설계 지시 준수
- **timed_out 이벤트**: `cancelled == false`일 때만 전송하지 않고, `timed_out`이면 무조건 best-effort 전송 — 연결이 살아있을 가능성이 높으므로 전송 시도
- **start_time 캡처**: `const auto`로 선언, 람다에 `[&start_time]`으로 참조 캡처 — 프로바이더 람다와 같은 스코프이므로 댕글링 없음
