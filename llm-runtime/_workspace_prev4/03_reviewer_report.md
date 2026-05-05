# 리뷰 보고서: Public API Ownership Fix

## 결론: 승인

Codex CRITICAL 항목 전부 해결됨.

---

## CRITICAL

없음.

---

## WARN

**W1. `on_token` by-value — std::function 복사 (STEP 2부터 carry-over)**
```cpp
void generate_stream(
    const std::string & prompt,
    std::function<void(const std::string &)> on_token);  // by-value
```
lvalue `std::function`을 전달하면 복사 발생.
현재 main.cpp의 비캡처 lambda는 이동 가능하여 실질 비용 없음.
HTTP 레이어에서 캡처 lambda 사용 시 복사 비용 발생 가능.
수정 방향: `std::function<...> &&` 오버로드 또는 `const std::function<...> &` 사용.
현재 사용 패턴에서 무해, 강제 수정 아님.

---

## INFO

**I1. 토큰당 힙 할당 1회 (설계 의도된 비용)**
trampoline의 `std::string(sv)`가 STEP 2.5에서 제거한 할당을 재도입한다.
이는 공개 API 안전성의 필요 비용으로 설계 문서에 명시됨.
C → trampoline 구간(`raw pointer → string_view`)은 여전히 zero-copy.
복사 지점이 trampoline 내부 1곳으로 명확히 고정됨.

**I2. `string_view` 내부 사용이 설계 의도를 명시**
```cpp
const std::string_view sv(text, size);  // zero-copy: C 레이어 데이터 참조
(*fn)(std::string(sv));                 // 소유권 이전: 단 1회 복사
```
두 줄의 역할이 코드 자체로 명확히 구분됨.
`std::string(text, size)` 한 줄로 줄일 수도 있으나 설계 경계 문서화 측면에서 현재 형태가 우수.

---

## Codex CRITICAL 해결 요약

| 항목 | Before | After | 상태 |
|------|--------|-------|------|
| 공개 API `string_view` 노출 | `std::function<void(std::string_view)>` | `std::function<void(const std::string &)>` | ✅ 해결 |
| 헤더 `<string_view>` 노출 | `inference_engine.h`에 포함 | 제거, `.cpp`에만 내부 사용 | ✅ 해결 |
| async 호출자 위험 | HTTP 레이어가 `string_view` 저장 가능 | `string` 수신 — 소유권 보장 | ✅ 해결 |
| 레이어 위반 | 해당 없음 | 해당 없음 | ✅ 유지 |
