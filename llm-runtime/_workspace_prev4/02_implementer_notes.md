# Implementer Notes

## 설계 이탈 사항

없음.

## 결정 내역

- `inference_engine.cpp`에 `#include <string_view>` 유지:
  trampoline이 `const std::string_view sv(text, size)`를 명시적으로 사용.
  "내부 zero-copy → 단일 복사 지점"을 코드로 문서화하기 위한 의도적 결정.

- `std::string(sv)` vs `std::string(text, size)`:
  둘은 동일하지만 `sv`를 경유하면 내부 경계가 명시된다.
  `text`에서 `sv`로 가는 구간이 zero-copy임을 독자가 읽을 수 있음.

## 잠재적 이슈

없음. llama_wrapper.cpp 미수정.
