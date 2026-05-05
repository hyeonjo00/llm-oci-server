# 설계 문서: Streaming Token Output

## 현황 감사

이전 실행에서 inference_engine.h, inference_engine.cpp가 이미 올바르게 업데이트됨.
main.cpp만 미완성 상태.

## C 레이어 분석

`llmr_llama_generate`의 `LlmRuntimeTokenCallback`은 이미 per-token 즉시 호출을 지원한다.
C 레이어 변경 불필요.

## 기 완료된 변경사항

**inference_engine.h:**
- `<functional>` 추가됨
- `generate()` 제거됨
- `generate_stream(prompt, std::function<void(const std::string&)>)` 추가됨

**inference_engine.cpp:**
- `append_token` 제거됨
- `invoke_token_callback` trampoline 구현됨 (std::function* → C callback 브릿지)
- `generate_stream()` 구현됨 — `&on_token`을 user 포인터로 전달

## 남은 작업: main.cpp

**제거:**
```cpp
const std::string output = engine.generate(prompt);
std::cout << output << std::flush;
```

**교체:**
```cpp
engine.generate_stream(prompt, [](const std::string & token) {
    std::cout << token << std::flush;
});
```

`<iterator>` include 유지 — `std::istreambuf_iterator<char>`로 stdin 읽기에 필요.
`<string>` 유지 — `std::string prompt` 선언에 필요.

## 호출 흐름 (완성 후)

```
main.cpp lambda
  → InferenceEngine::generate_stream
    → llmr_llama_generate(..., invoke_token_callback, &on_token, ...)
      → llama_wrapper.cpp 루프: 토큰 샘플링 → callback(piece, size, user) 즉시 호출
        → invoke_token_callback → (*fn)(std::string(text, size))
          → std::cout << token << std::flush  ← true streaming
```
