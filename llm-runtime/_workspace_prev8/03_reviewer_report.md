# Reviewer Report: max_tokens + Timeout + Prompt Validation

## 결론
APPROVED

---

## CRITICAL
없음

---

## MAJOR
없음

---

## WARN

- **W1. `start_time` 캡처 위치 — mutex 대기 시간이 타임아웃에 포함됨**
  `start_time`은 콘텐츠 프로바이더 람다 진입 직후, `std::lock_guard` 획득 이전에 설정됩니다.
  동시 요청이 많아 mutex 경합이 발생하면, 뒤에 들어온 요청은 실제 추론을 시작하기도 전에 `kTimeoutSeconds(30s)` 를 소진할 수 있습니다.
  의도된 동작인지 명확하지 않습니다. mutex 획득 이후로 `start_time`을 옮기면 추론 자체에 30초를 보장할 수 있습니다.
  ```cpp
  // 현재 (mutex 획득 전 시작)
  const auto start_time = std::chrono::steady_clock::now();
  bool timed_out = false;
  bool cancelled = false;
  {
      std::lock_guard<std::mutex> lock(impl_->inference_mutex);
      // ...
  }

  // 개선안 (추론 시작 시점 기준)
  {
      std::lock_guard<std::mutex> lock(impl_->inference_mutex);
      const auto start_time = std::chrono::steady_clock::now();
      // ...
  }
  ```

- **W2. `sse_event` 헬퍼의 `+` 연산자 연쇄**
  `"event: " + name + "\ndata: " + data.dump() + "\n\n"` 는 최소 4회의 `std::string` 임시 객체를 생성합니다.
  `std::string::reserve` 또는 `fmt::format`/`std::format`(C++20) 으로 교체하면 할당 횟수를 줄일 수 있습니다.
  토큰당 한 번씩 호출되므로 누적 비용이 있습니다.

- **W3. `engine`의 `max_tokens <= 0` 방어적 throw — CLI 경로에서도 사실상 도달 불가능**
  server 경로에서는 `max_tokens <= 0`을 HTTP 400으로 이미 거부합니다.
  CLI 경로(`main.cpp`)에서는 `kCliMaxTokens = 256`으로 고정이므로 역시 throw에 도달할 수 없습니다.
  방어적 코드로서의 존재는 설계 의도(이중 방어)에 따라 유지할 수 있으나, 미래에 engine을 외부에 노출하는 경우에만 실질적으로 동작합니다.
  주석으로 의도를 명시하거나, 또는 `assert`로 대체하는 것도 고려할 수 있습니다.

---

## INFO

- **I1. `max_tokens > kMaxTokensLimit` 클램프가 클라이언트에 통보되지 않음**
  요청 값이 조용히 1024로 제한되므로 클라이언트는 실제 적용된 값을 알 수 없습니다.
  현재 설계 범위 밖이며 문제는 아니나, 향후 응답 헤더(`X-Applied-Max-Tokens` 등) 또는 SSE 메타 이벤트로 통보하면 디버깅 편의성이 향상됩니다.

- **I2. `cancelled` 플래그가 타임아웃 경로에서는 설정되지 않음**
  타임아웃 후 `timed_out == true, cancelled == false`인 상태에서 `sink.write`가 실패해도 `cancelled`는 `false`로 남습니다.
  현재 코드에서 이 두 플래그의 조합으로 판단하는 로직이 없으므로 실용적 문제는 없지만, 상태 일관성 관점에서는 주석으로 두 플래그의 의미와 상호 배타성 여부를 명시하면 가독성이 높아집니다.

- **I3. 프롬프트 UTF-8 바이트 경계 미검사**
  `prompt.size() > kMaxPromptBytes`는 바이트 단위로 체크합니다. 한국어·중국어 등 멀티바이트 문자 사용 시 토큰 수 대비 바이트 수가 크게 달라집니다. 현재 설계는 바이트 제한으로 의도적으로 단순화했으며 문제없습니다. 향후 토큰 기반 제한으로 전환 시 llama tokenizer를 활용하는 방향을 고려할 수 있습니다.

---

## 체크리스트 결과

| 항목 | 결과 | 비고 |
|------|------|------|
| **CRITICAL-1** `kTimeoutSeconds` 캡처 없이 람다에서 사용 가능한가? | PASS | `constexpr` 상수는 ODR-used가 아니면 캡처 없이 람다에서 직접 참조 가능 (C++14~). `>= kTimeoutSeconds` 비교는 상수 표현식 문맥이므로 캡처 불필요. 컴파일 오류 없음. |
| **CRITICAL-2** `on_token` `&on_token` 전달 생명주기 안전성 | PASS | `generate_stream`이 `on_token`을 값으로 받으므로 스택에 살아있음. `llmr_llama_generate`는 동기 호출이므로 함수 반환 전까지 포인터 유효. 댕글링 없음. |
| **CRITICAL-3** server 검증 후 engine `throw` 도달 불가능 여부 | PASS (WARN) | server → `max_tokens > 0` 보장, CLI → 256 고정. engine throw는 현재 경로에서 도달 불가능. 방어적 코드로 유지는 적절하나 도달 가능 경로 부재는 W3으로 기록. |
| **CRITICAL-4** `timed_out + cancelled` 동시 발생 시 `sink.write` 실패 무시 | PASS | `sink.write` 반환값을 무시하는 best-effort 설계. 연결 끊김 시 실패해도 예외 발생 없음. 정상 동작. |
| **CRITICAL-5** `start_time`이 mutex 외부 선언 — 대기 시간 포함 | WARN | 의도 불명확. mutex 대기 시간이 포함되어 실제 추론 시간이 줄어들 수 있음. W1으로 기록. |
| **MAJOR-1** `max_tokens`가 `llmr_llama_generate`에 실제 전달되는가? | PASS | `inference_engine.cpp`에서 `llmr_llama_generate(impl_->handle, prompt.c_str(), max_tokens, ...)` 로 명시적으로 전달됨. `bindings/llama_wrapper.cpp`의 루프가 `max_new_tokens`로 이를 사용함. |
| **MAJOR-2** 프롬프트 32KB 검증 존재 여부 | PASS | `server/server.cpp`에 `kMaxPromptBytes = 32768`, `if (prompt.size() > kMaxPromptBytes)` → 400 처리 확인. |
| **MAJOR-3** SSE `sse_event` 포맷 올바른가? | PASS | `sse_event`가 `"event: " + name + "\ndata: " + data.dump() + "\n\n"` 생성. SSE 규격(`event:`, `data:`, 빈 줄) 준수. JSON body는 `nlohmann::json::dump()` 사용으로 이스케이프 안전. |
| **MAJOR-4** done 이벤트가 timeout 후 전송되지 않는가? | PASS | `if (timed_out) { ... } else if (!cancelled) { done }` 구조로 `timed_out == true`이면 done 이벤트 미전송. 올바름. |
| **MAJOR-5** CLI 모드에서 `generate_stream(prompt, kCliMaxTokens, callback)` 호출 | PASS | `main.cpp`에 `constexpr int kCliMaxTokens = 256;` 선언 후 `engine.generate_stream(prompt, kCliMaxTokens, ...)` 호출 확인. |
| **WARN-1** `sse_event` `+` 연산 비효율 | WARN | 토큰당 4회 이상 임시 객체 생성. `reserve` 또는 `std::format` 권장. W2로 기록. |
| **WARN-2** `std::move(token)` 이동 의미론 | PASS | 콜백 파라미터가 `std::string token` (값 타입)이므로 `std::move(token)`은 올바른 이동. UB 없음. |
