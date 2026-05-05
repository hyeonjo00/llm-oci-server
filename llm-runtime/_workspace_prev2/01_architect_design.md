# 설계 문서: Zero-Copy Token Passing (string_view)

## 요구사항

`std::string(text, size)` → `std::string_view(text, size)` 교체.
콜백 시그니처: `std::function<void(const std::string &)>` → `std::function<void(std::string_view)>`.

## C 레이어 분석

`llama_wrapper.cpp` 변경 없음. `LlmRuntimeTokenCallback`은 `(const char*, size_t, void*)` 이미
raw pointer 전달 — 제로 카피 설계에 적합.

## 수명 안전성 분석

```
llama_wrapper.cpp 생성 루프:
  const std::string piece = token_to_piece(...);   ← 스택 소유 string
  callback(piece.data(), piece.size(), user);       ← 동기 호출, piece 살아있음
    → invoke_token_callback
        std::string_view sv(text, size);            ← piece.data() 차용
        (*fn)(sv);                                  ← 콜백 동기 실행 후 반환
  // piece 소멸 — sv는 이미 스코프 밖
```

콜백 내에서 `string_view`를 저장하지 않는 한 안전.
**저장 금지는 호출자 책임 — reviewer가 main.cpp lambda에서 저장 여부를 검증해야 함.**

## 변경 파일 목록

### inference_engine.h
- `#include <string_view>` 추가
- `std::function<void(const std::string &)>` → `std::function<void(std::string_view)>`
- `#include <string>` 유지 (load_model, generate_stream prompt 파라미터)

### inference_engine.cpp
- `#include <string_view>` 추가 (직접 사용하므로 명시)
- trampoline 타입 캐스트: `std::function<void(std::string_view)> *`
- trampoline 호출: `(*fn)(std::string_view(text, size))` — 힙 할당 없음
- `#include <functional>` 유지, `#include <string>` 유지

### main.cpp
- lambda 파라미터: `const std::string & token` → `std::string_view token`
- `#include <string_view>` 추가
- `string_view`를 즉시 출력 후 저장 없음 — 수명 안전

## 확인 필요 항목

- main.cpp lambda가 token을 저장하지 않고 즉시 사용하는지 → reviewer 검증
