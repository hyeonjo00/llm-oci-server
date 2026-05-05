# 리뷰 보고서

## 결론: 승인

## CRITICAL

없음.

## WARN

**W1. `on_token` by-value 파라미터 — std::function 복사 비용**
```cpp
void InferenceEngine::generate_stream(
    const std::string & prompt,
    std::function<void(const std::string &)> on_token)  // by-value
```
캡처가 있는 lambda를 lvalue로 전달하면 `std::function`이 복사된다.
`main.cpp`의 비캡처 lambda는 복사 비용이 없지만, 향후 캡처 lambda 사용 시 비용 발생.
수정 방향: `std::function<...> &&` 또는 `const std::function<...> &` 오버로드 추가.
현재 사용 패턴에서는 무해하므로 강제 수정 아님.

## INFO

**I1. `std::string(text, size)` — 토큰당 힙 할당 1회**
trampoline에서 매 토큰마다 `std::string` 생성.
요구사항이 `const std::string &` 콜백 시그니처를 명시하므로 현재 설계상 불가피.
향후 성능 요구 시 `std::string_view` 오버로드 추가 가능.

## 설계-구현 일치 여부

- inference_engine.h: generate_stream 시그니처 일치 ✅
- inference_engine.cpp: invoke_token_callback trampoline + generate_stream 구현 일치 ✅
- main.cpp: generate_stream + flush lambda 일치 ✅
- llama_wrapper.cpp: 변경 없음 (설계대로) ✅
- C 레이어 신규 함수 없음 (설계대로) ✅
