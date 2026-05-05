# Implementer Notes: Observability + Production Polish (STEP 6)

## 수정된 파일

| 파일 | 변경 |
|------|------|
| `server/engine_pool.h` | `available()` → `valid()` |
| `server/engine_pool.cpp` | `#include <cassert>/<iostream>`, checkout/release/exhausted 로그, `assert` |
| `server/server.cpp` | `#include <atomic>/<iostream>`, `g_request_counter`, req_id, 키 로그 6종, Retry-After, `valid()` |
| `main.cpp` | 서버 시작 5줄 구조화 로그 |

## 파일별 변경 상세

### engine_pool.h
- `bool available()` → `bool valid()` (1줄 변경)

### engine_pool.cpp
- `#include <cassert>`, `#include <iostream>` 추가
- `try_checkout()`: `available_[i] = 0` 후 `[pool] checkout index=i` 출력; 루프 후 `[pool] exhausted` 출력
- `release()`: `assert(available_[index] == 0)` 추가; `available_[index] = 1` 후 `[pool] release index=index` 출력

### server/server.cpp
- `#include <atomic>`, `#include <iostream>` 추가
- 익명 namespace에 `std::atomic<unsigned long long> g_request_counter{0}` 추가
- 핸들러 진입 직후: `req_id = ++g_request_counter`, `[req=N] start` 로그
- 503 분기: `lease.valid()` (기존 `lease.available()`) + `Retry-After: 2` 헤더 추가
- 내용 프로바이더 람다: `req_id` 값 캡처 추가
- `[req=N] generate start` — `generate_stream()` 직전
- 콜백 내: `token_count` 변수, 타임아웃 시 `[req=N] timeout`, 취소 시 `[req=N] cancelled`
- 정상 완료 시: `[req=N] done tokens=K` 후 done SSE 이벤트

### main.cpp
- 기존 단일 `"listening on..."` → 5줄 `[server]` 구조화 로그로 교체

## 설계 문서와의 차이

- `token_count` 증가 위치: `sink.write()` 성공 **후** 증가 (설계는 명시하지 않음). 성공적으로 전송된 토큰 수를 나타냄.
- 503 에러 메시지: 설계 문서의 `"engine pool exhausted"` 대신 기존 API 메시지 `"all inference workers are busy"` 유지 (하위 호환).
- 내부 콜백 캡처: `req_id`는 값 캡처(`unsigned long long`), `token_count`는 참조 캡처 — 생명주기 안전.
