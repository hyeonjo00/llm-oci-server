# 리뷰 보고서: HTTP + SSE 설계 (STEP 3 Design-Only)

## 결론: 승인 (설계 문서 기준)

---

## CRITICAL

없음.

### 검증 항목별 결과

**string_view를 콜백 스코프 밖에 저장하는가?**
→ SSE 콜백에서 `nlohmann::json`에 `std::string(token)` 복사 후 즉시 소비.
  `string_view`를 멤버, 컨테이너, 캡처 변수에 저장하는 경로 없음. ✅

**비동기 쓰기에서 string_view를 사용하는가?**
→ 스레딩 모델이 thread-per-request + 동기 SSE 쓰기로 명시됨.
  `set_chunked_content_provider` 콜백은 cpp-httplib의 요청 스레드에서 동기 실행됨.
  비동기 큐 경로는 STEP 3 범위 외로 명시적 배제. ✅

**llama.cpp를 HTTP 레이어에서 직접 호출하는가?**
→ `server.cpp`가 `InferenceEngine`을 통해서만 추론 호출.
  `llama_*` API 직접 접근 없음. 레이어 분리 유지. ✅

**취소/에러 거동이 명확히 정의되었는가?**
→ 스트림 시작 전 에러: HTTP 400/503
→ 스트림 중 예외: `event: error` SSE 이벤트
→ 클라이언트 단절: run-to-completion (STEP 3 범위 내 허용, 이유 명시됨) ✅

---

## WARN

**W1. `string_view` → JSON 문자열 복사 비용**
`nlohmann::json`에서 `std::string(token)` 생성 시 토큰당 1회 힙 할당 발생.
이는 JSON 이스케이프를 위해 불가피하고, 설계 문서에 명시됨.
SSE 프레이밍 비용으로 허용 가능 — 추가 복사(view → 별도 string → json) 없이
직접 JSON에 전달함. STEP 2.5의 zero-copy는 SSE 경계에서 최소 필요 복사로 확장됨.

**W2. `max_new_tokens` 검증 미정의**
HTTP 요청에서 받은 `max_new_tokens` 값의 유효 범위 검사 규칙이 설계에 없음.
음수, 0, 또는 컨텍스트 크기(2048)를 초과하는 값을 그대로 `llmr_llama_generate`에
전달하면 기존 경계 검사(`n_prompt + max_new_tokens > kContextTokens`)에서 에러 반환.
구현 시 HTTP 레이어에서 `1 ≤ max_new_tokens ≤ 2048` 범위 사전 검사 권장.

**W3. `kDefaultMaxNewTokens` 제거 후 `GenerateParams` 기본값 중복**
현재 `kDefaultMaxNewTokens = 256`과 `GenerateParams::max_new_tokens = 256`이 동일.
제거 후 단일 진실의 원천은 `GenerateParams`이다. 구현 시 확인.

**W4. SseServer::stop() 미완성**
설계 문서가 `stop()` 구현을 "PIMPL 필요 시" 미결로 남겼음.
프로세스 종료 외의 정상 셧다운이 필요하면 구현 전 확정 필요.

---

## INFO

**I1. 동시 요청 처리 한계**
`inference_mutex`로 요청을 직렬화하므로 동시 요청 시 대기 발생.
설계 문서가 이를 인지하고 STEP 4에서 엔진 풀로 해결하도록 미결 처리함. ✅

**I2. FetchContent 네트워크 의존**
빌드 시 인터넷 필요. 오프라인 환경 대안이 구현 계획 미결 사항으로 포함됨. ✅

**I3. JSON 이스케이프 설계 결정 타당**
수동 문자열 조립(`"event: token\ndata: {\"text\":\"" + token + "\"}\n\n`)은
토큰에 `"`, `\`, 제어 문자가 포함될 때 JSON 파싱 오류를 유발한다.
`nlohmann::json`을 통한 직렬화로 이 위험을 제거한 설계 결정 타당. ✅

---

## 설계-구현 계획 일치 여부

| 설계 항목 | 구현 계획 반영 |
|----------|-------------|
| cpp-httplib 선택 | FetchContent 추가 계획 포함 ✅ |
| GenerateParams 추가 | inference_engine.h/cpp 변경 계획 포함 ✅ |
| SseServer 모듈 분리 | server/server.h, server/server.cpp 신규 파일 계획 ✅ |
| string_view 소유권 경계 | 콜백 내 `std::string(token)` 1회 복사 명시 ✅ |
| inference_mutex 직렬화 | server.cpp 구현 계획에 포함 ✅ |
| main.cpp --serve 분기 | 플래그 파싱 계획 포함 ✅ |
| llama_wrapper.cpp 미수정 | 변경 계획 없음 ✅ |
