---
name: llm-feature
description: llm-runtime 프로젝트의 llama.cpp 기반 기능 구현 지식. inference_engine / llama_wrapper 수정, C/C++ 레이어 패턴, 에러 처리 규칙을 포함한다. 이 프로젝트의 C++ 코드를 읽거나 수정할 때 반드시 참조하라.
---

## 프로젝트 아키텍처

세 레이어로 구성된다:

```
main.cpp
  └─ InferenceEngine (C++ public API, PIMPL)
       └─ llmr_* C 함수 (extern "C" 인터페이스)
            └─ llama.cpp API (llama_*, ggml_*)
```

각 레이어 경계를 넘을 때는 C 인터페이스(`llmr_*`)를 통한다. 이 분리를 유지하면 llama.cpp 버전 교체 시 `llama_wrapper.cpp`만 수정하면 된다.

## 에러 처리 패턴

`llama_wrapper.cpp` (C 레이어):
- `set_error(buffer, size, message)` — null 안전, 크기 초과 방지
- 실패 경로: `set_error` → `return false`
- nullptr 반환하는 llama API: `if (ptr == nullptr) { set_error(...); return false; }`
- 음수 반환하는 llama API: `if (n < 0) { set_error(...); return false; }`

`inference_engine.cpp` (C++ 레이어):
- `checked_error(fallback, error)` — 에러 버퍼가 비어있으면 fallback 메시지 사용
- 실패 경로: `throw std::runtime_error(checked_error(...))`
- 에러 버퍼 선언: `char error[kErrorBufferSize] = {};` (zero-init 필수)

## llama.cpp 리소스 생명주기

`LlmRuntimeLlamaHandle`이 세 오브젝트를 소유한다:

```
생성 순서: model → context → sampler (vocab은 model에서 가져옴)
해제 순서: sampler → context → model (반드시 역순)
```

재로드(`llmr_llama_load_model` 재호출) 시: 기존 sampler → context → model을 먼저 해제한 뒤 새로 생성한다. 현재 코드가 이 패턴을 구현하고 있다.

## 현재 기본 파라미터

```cpp
constexpr int kContextTokens = 2048;      // llama_wrapper.cpp
constexpr int kDefaultMaxNewTokens = 256; // inference_engine.cpp
constexpr std::size_t kErrorBufferSize = 1024; // inference_engine.cpp
```

새 파라미터를 상수화할 때는 이 패턴을 따른다.

## 컨텍스트 경계 검사

`llmr_llama_generate`에서 이미 수행:
```cpp
if (n_prompt + max_new_tokens > kContextTokens) {
    set_error(error, error_size, "prompt and generation exceed context window");
    return false;
}
```
컨텍스트 크기를 변경하거나 동적으로 설정할 때 이 검사도 함께 업데이트한다.

## 토큰화 패턴

두 단계로 실행한다 — 먼저 크기를 얻고, 그 크기로 버퍼를 할당한 뒤 실제 토큰화:
```cpp
// 1단계: 크기 확인 (nullptr 버퍼, 0 크기로 호출 → 음수 반환이 필요한 크기)
const int n = -llama_tokenize(vocab, text, len, nullptr, 0, true, true);
// 2단계: 실제 토큰화
std::vector<llama_token> tokens(n);
llama_tokenize(vocab, text, len, tokens.data(), tokens.size(), true, true);
```

## 코딩 규칙

- 네이밍: `snake_case`, 상수는 `kCamelCase`
- 매직 넘버 금지: `constexpr`로 상수화
- 주석 없음: 이름으로 의도 전달
- `namespace { ... }` 익명 네임스페이스로 파일 내부 함수 격리
- `extern "C"` 블록은 헤더 선언과 구현 양쪽에 명시

## 새 기능 추가 시 체크리스트

1. `inference_engine.h`에 public 메서드 추가
2. `inference_engine.cpp`에 `Impl` 경유 구현, `checked_error` 패턴
3. `llama_wrapper.cpp`에 `llmr_*` C 함수 추가 (헤더 선언 + 구현)
4. `LlmRuntimeLlamaHandle`에 새 멤버 추가 시 소멸자와 재로드 경로에서 해제 코드 추가
5. 컨텍스트 크기에 영향을 주면 경계 검사 업데이트
