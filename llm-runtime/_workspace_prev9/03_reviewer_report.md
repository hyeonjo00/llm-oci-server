# Reviewer Report: Timeout Accuracy + SSE Allocation Fix

## 결론
APPROVED

---

## CRITICAL

없음

---

## MAJOR

없음 (M1 수정 완료: reserve 27 → 30)

> **M1 수정 확인:** `result.reserve(30 + escaped.size())`로 변경됨.
> - prefix `"event: token\ndata: {\"text\":"` = 27바이트 ✓
> - suffix `"}\n\n"` = 3바이트 ✓
> - 합계 30 → `reserve(30 + escaped.size())` 정확함 ✓
> - 단일 할당 보장 복원. 매 호출마다 발생하던 불필요한 재할당 제거됨.

---

## WARN

**W1. `sse_event` payload 변수 — move 미활용**

```cpp
std::string payload = data.dump();
std::string result;
result.reserve(16 + name.size() + payload.size());
result.append("event: ");
result.append(name);
result.append("\ndata: ");
result.append(payload);   // payload를 copy-append
result.append("\n\n");
return result;
```

`payload`는 `result`에 append된 후 더 이상 사용되지 않는다. 현재 코드는 `payload` → `result`로 복사(append)한다. `append(std::move(payload))`는 C++ 표준 라이브러리가 명시적 move overload를 제공하지 않으므로 move 자체로 이득을 볼 수 없다(append는 복사가 필수). 그러나 `payload`를 먼저 `result`에 swap 후 앞뒤에 prepend/append하는 방식은 지나친 복잡성을 유발하므로, 현재 방식(reserve + append)이 실용적으로 최선이다.

실질적 영향 없음 — 단순 확인 목적으로 WARN에 기록한다.

**W2. error-path `sink.write` 반환값 미확인 (carry-over from STEP 3.5)**

`catch` 블록 및 타임아웃 분기에서 `sink.write()` 반환값을 확인하지 않는다. 연결이 이미 끊긴 상태라면 false가 반환되지만, 어차피 `sink.done()`이 바로 뒤에 호출되므로 실용적 문제는 없다. 이전 리뷰(STEP 3.5)에서 carry-over된 사항으로 재기록한다.

---

## INFO

**I1. `token_sse_event` — `nlohmann::json(text)` 임시 객체 1회 잔존**

`nlohmann::json(text).dump()`는 `nlohmann::json` 임시 객체를 1회 생성한다. 이는 이스케이프 처리를 위해 불가피하며 설계 의도에 부합한다. 전체 JSON 객체(`{{"text", token}}`) 생성 대비 비용은 대폭 감소했다. 추후 nlohmann::json의 `detail::dump` 내부 함수를 직접 호출하거나 수동 이스케이프 루틴을 구현하면 이 임시 객체마저 제거할 수 있으나, 현재 범위에서 불필요하다.

**I2. `sink.done()` mutex 외부 호출 — 의도적 설계 확인**

`sink.done()`이 `lock_guard` 블록 밖에서 호출된다. 이는 mutex 보유 중 잠재적 블로킹 I/O 호출을 피하는 올바른 설계다. done 이후 mutex가 해제되어도 `start_time`, `timed_out`, `cancelled`에 대한 접근은 없으므로 댕글링 참조 없음.

**I3. `kTimeoutSeconds` 캡처 불필요 확인**

`constexpr long long kTimeoutSeconds`는 anonymous namespace에 선언된 상수다. 람다 내에서 `>= kTimeoutSeconds` 비교는 ODR-use가 아니므로 C++14 이상에서 캡처 없이 사용 가능하다. 컴파일 오류 없음.

---

## 체크리스트 결과

| 항목 | 결과 | 비고 |
|------|------|------|
| **CRITICAL-1** `start_time`이 `lock_guard` 블록 내부에 선언되었는가? | PASS | `std::lock_guard<std::mutex> lock(...)` 직후에 `const auto start_time = now()` 선언. mutex 대기 시간 완전 제외. |
| **CRITICAL-1b** 람다가 `&start_time`을 캡처하나 댕글링 참조가 없는가? | PASS | `generate_stream`은 동기 호출. 내부 콜백은 함수 반환 전에만 실행됨. `start_time`은 lock 블록 내에서 유효. |
| **CRITICAL-2** `token_sse_event` 포맷이 `event: token\ndata: {"text":"<value>"}\n\n`인가? | PASS | prefix `event: token\ndata: {"text":` + `nlohmann::json(text).dump()` (따옴표 포함 이스케이프 처리된 JSON string) + `}\n\n`. 포맷 정확. |
| **CRITICAL-2b** `nlohmann::json(text).dump()`가 따옴표 포함 JSON string을 반환하는가? | PASS | `text="hello"` → `dump()="\"hello\""`. 특수문자·제어문자 이스케이프도 올바르게 처리됨. |
| **CRITICAL-3** `timed_out`/`cancelled` 체크가 lock 블록 내에서 처리되는가? | PASS | `if (timed_out) ... else if (!cancelled) ...` 구문이 lock_guard 블록 내 try 블록 안에 있음. `sink.done()`은 lock 해제 후. |
| **CRITICAL-4** 캡처된 `&start_time`, `&timed_out`, `&cancelled`의 생명주기가 람다 실행 기간 동안 유효한가? | PASS | 세 변수 모두 lock 블록 내에 선언. `generate_stream` 동기 호출이므로 콜백 실행 중 항상 유효. |
| **CRITICAL-5** `kTimeoutSeconds` 캡처 없이 람다 내 사용 가능한가? | PASS | `constexpr` 상수, ODR-use 아님, C++14 이상에서 캡처 불필요. |
| **MAJOR-1** `sse_event` reserve 크기 `16 + name.size() + payload.size()` 정확한가? | PASS | `"event: "`(7) + `"\ndata: "`(7) + `"\n\n"`(2) = 16. 정확. |
| **MAJOR-2** `token_sse_event` reserve 크기 `30 + escaped.size()` 정확한가? | **PASS** | prefix 27바이트 + suffix 3바이트 = 30. `reserve(30 + escaped.size())`로 수정 완료. M1 해결됨. |
| **MAJOR-3** `nlohmann::json(text).dump()` 반환값에 따옴표 포함되는가? | PASS | `dump()` 결과는 `"\"hello\""`. 최종 출력 `{"text":"hello"}` 형태로 정확. |
| **MAJOR-4** `sink.done()` 호출이 lock 블록 밖에서 일어나는가? | PASS | 구조 확인: `{ lock_guard ... }` 블록 닫힌 후 `sink.done()` 호출. lock 보유 중 done 호출 없음. 잠재적 데드락 위험 없음. |
| **WARN-1** `token_sse_event` reserve 크기가 실제보다 작아 재할당 발생하는가? | **PASS** | M1 수정(reserve 27 → 30)으로 재할당 문제 해결됨. |
| **WARN-2** `sse_event`에서 `payload` move 가능한가? | N/A | `append(const std::string &)`는 복사가 필수. move-append overload 없음. 현재 방식이 최선. |
