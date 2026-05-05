# Reviewer Report: Observability + Production Polish (STEP 6)

## 결론
APPROVED

---

## CRITICAL
없음

---

## MAJOR

### M1. 400 오류 경로에서 req_id 오류 로그 누락 (MAJOR — 의도 불명확)

`[req=N] start` 로그는 JSON 파싱 실패·prompt 검증 실패 등 모든 400 반환 경로에서도 출력된다.
이는 "요청이 수신되었다"는 사실을 기록하는 의도로 해석할 수 있어 **의도된 동작**으로 볼 수 있다.
그러나 `[req=N] start` 만 있고 왜 400이 반환됐는지 설명하는 오류 로그가 없으므로, 프로덕션에서 로그만으로 원인 파악이 어렵다.

**권고:** 각 400 경로에 `[req=N] 400 <reason>` 로그를 한 줄 추가할 것.

```cpp
// 예시
std::cerr << "[req=" << req_id << "] 400 invalid JSON\n";
std::cerr << "[req=" << req_id << "] 400 missing prompt\n";
std::cerr << "[req=" << req_id << "] 400 prompt too long\n";
```

APPROVED에 포함하되, 후속 이터레이션에서 수정 권장.

---

## WARN

### W1. try_checkout() — mutex 보유 중 std::cerr 출력

`try_checkout()` 내부에서 `std::lock_guard` 보유 상태로 `std::cerr` 출력이 발생한다.
`std::cerr`는 내부적으로 자체 뮤텍스를 보유하므로 lock 순서가
`pool_mutex → cerr_mutex` 로 고정된다.

`release()`도 동일 패턴이므로 두 함수 모두 일관성은 유지된다.
`std::cerr`는 재진입하지 않으며, httplib 스레드가 `cerr_mutex → pool_mutex` 순으로 잠그는 경로가 없으므로 **데드락 위험은 실질적으로 없다.**
다만 mutex 보유 구간이 늘어나 lock contention이 증가할 수 있다.

**권고(선택):** 로그 문자열을 생성한 뒤 mutex 해제 후 출력하는 패턴으로 개선 가능하나, 현재 규모에서는 허용 범위.

### W2. std::cerr — flush 없이 '\n' 사용

`'\n'` 사용으로 불필요한 flush를 회피한 것은 의도된 설계(architect 설계 문서 항목 7)이며 올바르다.
단, 프로세스 비정상 종료 시 버퍼에 남은 로그가 유실될 수 있다.
현재 `std::cerr`는 기본적으로 unbuffered이므로 실제로는 즉시 출력되며 문제없다.

### W3. token_count — 성공 전송 토큰만 카운트

타임아웃·취소 경우 마지막으로 전송된 토큰은 `token_count`에 포함되지 않는다.
`sink.write()` 실패 시 이미 `return false`이므로 `++token_count`가 실행되지 않는 것은 **의도된 일관성**이다 (성공 전송 토큰 수).
`[req=N] done tokens=K` 는 `!cancelled && !timed_out` 조건에서만 출력되므로 로그 해석에 혼란 없음.

### W4. main.cpp — 로그 출력 시점이 listen() 이전

```cpp
std::cerr << "[server] listening on 0.0.0.0:" << port << '\n';
server.listen("0.0.0.0", port);  // 이 줄에서 실제 포트 바인딩
```

`listen()` 호출 전에 "listening on..." 로그를 출력한다.
포트 바인딩 실패 시 "listening on..." 을 출력한 직후 오류가 발생하므로 혼동 가능성이 있다.
규모가 작은 현재 코드에서는 허용 범위이나, 향후 `listen()` 성공 여부를 콜백으로 확인하는 방식으로 개선을 권장.

---

## INFO

### I1. CRITICAL 체크리스트 전체 통과

1. **assert(available_[index] == 0) — 빈 Lease 소멸 시 release() 미호출 확인**

   `Lease::~Lease()`는 `pool_ != nullptr` 조건으로 `release()`를 호출한다.
   기본 생성자로 만든 빈 Lease(`pool_ == nullptr`)는 소멸자에서 `release()`를 호출하지 않으므로 assert에 도달하지 않는다. **안전.**

2. **valid() 사용처 전수 확인 — available() 잔재 없음**

   - `server/engine_pool.h` L27: `bool valid() const { return pool_ != nullptr; }` — 정의 완료.
   - `server/server.cpp` L104: `if (!lease.valid())` — 호출 완료.
   - 프로젝트 전체에서 `available()` 패턴 검색 결과: `server/` 디렉터리 내 잔재 없음. **완전.**

3. **g_request_counter — atomic<unsigned long long> 다중 스레드 안전**

   `std::atomic<unsigned long long>`으로 선언, `++g_request_counter` (fetch_add 시퀀셜 일관성)로 증가.
   httplib가 멀티스레드 처리를 하더라도 req_id 중복·비원자적 접근 없음. **안전.**

4. **std::cerr — SSE 스트리밍 블로킹/순서 손상 여부**

   `std::cerr` 출력은 `sink.write()` 호출과 무관한 별도 fd(stderr)이다.
   콜백 내부 로그는 `sink.write()` 실패 감지 후 (`return false`) 출력하거나, 완료 후(`done tokens=K`) 출력하므로 SSE 스트리밍 바이트 스트림에 간섭하지 않는다. **안전.**

5. **try_checkout() 내 std::cerr — mutex 보유 중 데드락 가능성**

   위 W1에서 분석한 바와 같이, lock 순서가 프로젝트 전체에서 일관(`pool_mutex → cerr_mutex`)되므로 데드락 위험 없음. **안전.**

### I2. MAJOR 체크리스트 전체 통과

1. **[req=N] start — JSON 파싱 실패/400 경로에서도 출력**: 출력됨. 의도된 설계 (요청 수신 기록). M1 참조.
2. **[req=N] done tokens=K — !cancelled && !timed_out 조건**: `server.cpp` L154–L156, 조건 정확히 `!cancelled` 분기 내 (`timed_out` 이 아닌 경우의 else if 분기) 출력. 실제로는 `!timed_out && !cancelled` 와 동치. **올바름.**
3. **Retry-After 헤더 — 503 응답 포함 여부**: `server.cpp` L105, `res.set_header("Retry-After", "2")` 가 `res.status = 503` 이전에 설정됨. **포함됨.**
4. **400 오류 경로 req_id 오류 로그 누락**: M1에서 MAJOR로 분류. APPROVED에 포함.

### I3. 구현과 설계 문서 정합성

architect 설계 문서(01_architect_design.md)의 "Invariants" 항목 전체가 구현에 반영됨:
- SSE 스트리밍 동작 유지 (token_sse_event/sse_event/sink.done() 변경 없음)
- 취소/타임아웃 콜백 반환값 메커니즘 유지
- `llama_wrapper.cpp` 미수정
- 외부 라이브러리 미도입

### I4. 이동 시맨틱 정확성

`Lease::operator=(Lease &&)` 구현에서 `this != &other` 자기 대입 체크 후,
현재 보유 중인 엔진을 먼저 `release()`하고 이동을 수행한다.
`std::make_shared<EnginePool::Lease>(std::move(lease))` 패턴도 올바르게 소유권 이전됨.

---

## 체크리스트 결과

| 항목 | 결과 | 비고 |
|------|------|------|
| **CRITICAL-1** assert — 빈 Lease 소멸 시 release() 미호출 확인 | PASS | pool_==nullptr 조건으로 release() 미호출, assert 도달 없음 |
| **CRITICAL-2** valid() 사용처 전수 확인, available() 잔재 없음 | PASS | server.cpp L104 valid() 호출, 잔재 없음 |
| **CRITICAL-3** g_request_counter — atomic 다중 스레드 안전 | PASS | std::atomic<unsigned long long> 선언, 원자적 증가 |
| **CRITICAL-4** std::cerr — SSE 스트리밍 블로킹/손상 여부 | PASS | stderr는 SSE 바이트 스트림과 별개, 순서 간섭 없음 |
| **CRITICAL-5** try_checkout() 내 cerr — mutex 보유 중 데드락 | PASS | lock 순서 일관, 실질적 데드락 위험 없음 |
| **MAJOR-1** [req=N] start — 400 경로 포함 출력 여부 | PASS(경고) | 의도된 동작. 단, 400 이유 로그 부재 — M1 참조 |
| **MAJOR-2** [req=N] done tokens=K — !cancelled && !timed_out 조건 | PASS | 조건 정확 |
| **MAJOR-3** Retry-After 헤더 — 503 포함 여부 | PASS | L105 res.set_header("Retry-After", "2") 확인 |
| **MAJOR-4** 400 경로 req_id 오류 로그 누락 | WARN→MAJOR | 후속 이터레이션 수정 권장 |
| **WARN-1** cerr — mutex 보유 중 flush 없이 '\n' | ACCEPTABLE | std::cerr unbuffered, 성능 영향 최소 |
| **WARN-2** token_count — 성공 전송 토큰만 카운트 | ACCEPTABLE | 의도된 일관성 |
