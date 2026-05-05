# 설계 문서: Fix Public API Ownership Boundary

## Codex 지적 사항

`inference_engine.h`의 공개 API가 `std::string_view`를 노출한다.
```cpp
// BEFORE (unsafe public API)
void generate_stream(
    const std::string & prompt,
    std::function<void(std::string_view)> on_token);
```
HTTP/SSE 레이어가 이 콜백을 사용할 때 `string_view`를 큐잉하거나 async-write하면
C 레이어의 `piece` 로컬이 이미 소멸한 상태가 된다 — 댕글링.

## 소유권 경계 설계

```
C 레이어 (llama_wrapper.cpp):
  callback(const char * text, size_t size, void * user)
    ↓  raw pointer 전달, 복사 없음 — zero-copy
────────────────────────────────────────────────────
Internal trampoline (inference_engine.cpp, anonymous namespace):
  string_view sv(text, size)   ← 내부 zero-copy 뷰 (공개 헤더에 없음)
  (*fn)(std::string(sv))       ← 단 1회 복사 → owned std::string 생성
────────────────────────────────────────────────────
Public callback (inference_engine.h에 노출):
  std::function<void(const std::string &)>
  → 호출자가 받는 것은 항상 소유 데이터 — 저장, 큐잉, async write 모두 안전
```

`string_view`는 `inference_engine.cpp` 익명 네임스페이스 내부에만 존재한다.
공개 헤더에는 `string_view` 관련 include와 타입이 일절 없다.

## 변경 결정

### inference_engine.h
- `#include <string_view>` 제거
- 콜백 타입: `std::function<void(std::string_view)>` → `std::function<void(const std::string &)>`

### inference_engine.cpp
- `#include <string_view>` **유지** (내부 trampoline이 `string_view`를 명시적으로 사용)
- trampoline 타입 캐스트: `std::function<void(const std::string &)> *`
- trampoline 본문:
  ```cpp
  const std::string_view sv(text, size);   // 내부 zero-copy 뷰
  (*fn)(std::string(sv));                  // 소유권 이전 — 단 1회 복사
  ```
- `generate_stream` 시그니처: `std::function<void(const std::string &)>`

### main.cpp
- `#include <string_view>` 제거
- lambda 파라미터: `std::string_view token` → `const std::string & token`

### llama_wrapper.cpp
- 변경 없음

## 성능 고려

`std::string_view`를 공개 API에서 제거하면 토큰당 힙 할당이 1회 재도입된다.
이는 **필요한 비용**이다. 이유:
- 공개 API 사용자(HTTP 레이어 포함)가 수명을 보장할 수 없음
- 1회 복사는 안전성과의 트레이드오프에서 유일한 올바른 선택
- C 레이어 → trampoline 구간은 여전히 zero-copy (raw pointer 전달)

"zero-copy internally"의 의미: C 레이어가 데이터를 넘기는 경로 자체는
trampoline의 `string_view`가 포인터만 가리키며 복사 없음.
단 1회의 복사가 일어나는 지점이 trampoline 내부로 명확히 고정된다.
