# 리뷰 보고서: Owned Callback Payload

## 결론: 승인

Codex "SAFE WITH CONDITIONS" 항목 전부 해결됨.

---

## CRITICAL

없음.

---

## MAJOR

없음.

단, **HTTP/SSE 구현 시 InferenceEngine 동시 접근 직렬화 필요** — InferenceEngine은 단일
`llama_context`를 가지므로 동시 호출 시 컨텍스트 오염 발생.
현재 코드 범위 밖이며 STEP 3 구현에서 반드시 처리해야 함 (아래 권고 참조).

---

## WARN

**W1. `on_token` by-value — std::function 복사 (STEP 2 carry-over)**
```cpp
void generate_stream(const std::string & prompt, std::function<void(std::string)> on_token);
```
HTTP/SSE 레이어에서 소켓을 캡처한 lambda는 lvalue로 전달되므로 `std::function` 복사 발생.
수정 방향: `std::function<void(std::string)> &&` 또는 template parameter로 교체.
현재 사용 패턴에서 실질 영향 없음.

---

## INFO

**I1. Move semantics — 추가 비용 없음 확인**
```cpp
(*fn)(std::string(sv));   // rvalue → std::string token으로 move-construct
```
`std::string(sv)`: 1회 힙 할당 (토큰 데이터 복사).
`std::string token` 파라미터: move-construct → 포인터 탈취, 0 추가 할당.
`const std::string &` 대비 비용 동일. 소유권만 명시적으로 전환됨.

---

## Codex 항목 해결 요약

| 항목 | Before | After | 상태 |
|------|--------|-------|------|
| 공개 콜백 `const std::string &` | `void(const std::string &)` | `void(std::string)` | ✅ 해결 |
| `.data()` 포인터 저장 가능 | 가능 (trampoline 스택 포인터) | 불가 (소유 데이터 포인터) | ✅ 해결 |
| 참조 저장 가능 | 가능 → 댕글링 | 불가 (by-value param) | ✅ 해결 |
| `string_view(tok)` 생성 후 저장 | 가능 → 댕글링 | 불가 (소유 string, 수명 보장) | ✅ 해결 |

---

## STEP 3 HTTP/SSE 구현 권고

### 동시성 직렬화

```cpp
// server/server.cpp
std::mutex inference_mutex;

svr.Post("/generate", [&](const Request & req, Response & res) {
    std::lock_guard lock(inference_mutex);   // 동시 요청 직렬화
    engine.generate_stream(prompt, params,
        [&sink](std::string token) {         // owned token — 완전 안전
            const std::string event = "event: token\ndata: "
                + nlohmann::json({{"text", std::move(token)}}).dump() + "\n\n";
            sink.write(event.data(), event.size());
        });
});
```

### 소유권 활용

HTTP/SSE 레이어에서 `std::string token`은 다음이 모두 안전하다:
- `sink.write(token.data(), token.size())` — 즉시 사용
- `queue.push(std::move(token))` — async 큐에 이동
- `captured_tokens.push_back(token)` — 저장
- `nlohmann::json j = {{"text", token}}` — JSON 직렬화
