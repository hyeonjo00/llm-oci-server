# 설계 문서: Owned Callback Payload (std::string by value)

## Codex 두 번째 패스 지적

`const std::string &` 콜백은 여전히 세 가지 실수를 허용한다:
1. `tok.data()` 포인터 저장 → trampoline 반환 후 댕글링
2. `const std::string *` 저장 → trampoline 반환 후 댕글링
3. `std::string_view(tok)` 생성 후 저장 → 동일

세 경우 모두 컴파일러가 경고 없이 통과한다. HTTP/SSE 레이어에서 실수할 여지가 있다.

## 해결책: std::string by value

```cpp
// 공개 API (AFTER)
void generate_stream(
    const std::string & prompt,
    std::function<void(std::string)> on_token);
```

콜백 파라미터가 값 타입이므로 호출자는 독립적으로 소유된 데이터를 받는다.
저장, 이동, 캡처, async 전달 모두 안전하다. 컴파일러가 강제한다.

## 내부 경로 (변경 없음)

trampoline은 이미 `std::string(sv)` rvalue를 생성한다:
```cpp
void invoke_token_callback(const char * text, std::size_t size, void * user) {
    auto * fn = static_cast<std::function<void(std::string)> *>(user);  // 타입만 변경
    const std::string_view sv(text, size);   // C 레이어 데이터 차용 — zero-copy
    (*fn)(std::string(sv));                  // rvalue → 콜백 파라미터로 이동
}
```

`std::string(sv)`는 rvalue다. `void(std::string)` 파라미터는 이 rvalue를 **move-construct**한다.
힙 재할당 없음 — 버퍼 소유권이 trampoline → 콜백 파라미터로 이동.

`void(const std::string &)` 대비 추가 비용: 없음.
`std::string(sv)` rvalue가 어차피 생성되므로, const ref 바인딩이든 value 이동이든 비용 동일.

## 변경 파일

### inference_engine.h
- `std::function<void(const std::string &)>` → `std::function<void(std::string)>`

### inference_engine.cpp
- trampoline 타입 캐스트: `std::function<void(std::string)> *`
- `generate_stream` 시그니처: `std::function<void(std::string)>`
- trampoline 본문 변경 없음 (`(*fn)(std::string(sv))` 그대로)

### main.cpp
- lambda 파라미터: `const std::string & token` → `std::string token`
- 의미론: 이제 caller가 명시적으로 소유권을 받는다

### llama_wrapper.cpp
- 변경 없음

## 동시성(concurrency) 계획 (Codex MAJOR 항목)

현재 InferenceEngine은 단일 `llama_context`를 소유한다.
동시 요청을 직렬화하지 않으면 컨텍스트가 오염된다.

HTTP/SSE(STEP 3) 구현 시 두 가지 안전한 옵션:

**옵션 A — Mutex 직렬화 (권장, STEP 3)**
```cpp
std::mutex inference_mutex;
// 각 요청 핸들러에서:
std::lock_guard lock(inference_mutex);
engine.generate_stream(prompt, params, callback);
```
구현 단순, 동시 처리 없음 (요청 대기).

**옵션 B — 엔진 풀 (STEP 4+)**
InferenceEngine N개 인스턴스 풀, 요청마다 유휴 엔진 대여.
메모리: 모델 × N, 복잡도 증가. 단계적 확장 권장.
