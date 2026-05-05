# 리뷰 보고서: HTTP + SSE Server (STEP 3)

## 결론: 승인 (MAJOR 1건 수정 완료)

---

## CRITICAL

없음.

### Codex 조건 검증 결과

| 조건 | 검증 |
|------|------|
| InferenceEngine 동시 호출 없음 | `std::lock_guard lock(impl_->inference_mutex)` in content provider ✅ |
| SSE가 string_view/char* 저장 안 함 | `std::string token` by-value + `std::move` into nlohmann::json ✅ |
| 토큰 소유권 유지 | `[&sink](std::string token)` — owned, 이동 후 소멸 ✅ |
| llama.cpp 직접 호출 없음 | server.cpp → engine_ → llmr_* 경로만 ✅ |
| llama_wrapper.cpp 미수정 | 변경 없음 ✅ |
| 토큰 즉시 스트리밍 | 각 `sink.write()` = 독립 HTTP chunk, 즉시 전송 ✅ |
| 에러를 SSE event로 발행 | `catch` → `sse_event("error", ...)` → `sink.write()` ✅ |

---

## MAJOR

**M1. 최대 요청 바디 크기 미설정 → 수정 완료**

cpp-httplib 기본값(1GB)을 4MB로 제한.
`impl_->svr.set_payload_max_length(4 * 1024 * 1024)` — 생성자에 추가됨.

---

## MINOR

**m1. `sink.write()` 반환값 미확인**
`httplib::DataSink::write(const char*, size_t)` returns `bool`.
클라이언트가 연결을 끊으면 `false` 반환. 현재 코드는 반환값 무시.
run-to-completion 정책(설계 의도)이라면 허용. 향후 조기 취소 구현 시 체크 필요.

**m2. `<mutex>`, `<string>` — server.cpp에서 직접 포함이나 transitive dependency**
httplib.h와 nlohmann/json.hpp 경유로도 사용 가능하지만 직접 포함이 올바른 실천.
현재 상태 유지 권장.

---

## 소유권 경로 최종 확인

```
llmr_llama_generate → invoke_token_callback
  string_view sv(text, size)            ← C 레이어 차용, 내부에만 존재
  (*fn)(std::string(sv))               ← 소유 이전
    [&sink](std::string token)          ← owned by value
    sse_event("token", {{"text", move(token)}})
      → nlohmann::json serialized string
      → sink.write(event.data(), ...)   ← 즉시 전송, 포인터 미저장
```

string_view, raw char*: server.cpp에 없음 ✅

---

## CMake 컴파일 리스크

| 항목 | 평가 |
|------|------|
| `FetchContent_MakeAvailable(httplib nlohmann_json)` | cpp-httplib v0.18.3, nlohmann/json v3.11.3은 CMake FetchContent 지원 ✅ |
| `httplib::httplib` INTERFACE target | cpp-httplib CMakeLists에서 생성, include 경로 자동 전파 ✅ |
| `nlohmann_json::nlohmann_json` | nlohmann/json CMakeLists에서 생성 ✅ |
| Windows 소켓 | httplib::httplib이 `ws2_32`/`wsock32` 링크를 INTERFACE로 처리 (v0.18+) ✅ |
| `server.cpp` include 경로 | `${CMAKE_SOURCE_DIR}` 포함으로 `"server/server.h"` 해석 가능 ✅ |

잠재적 빌드 리스크: llama.cpp 내부 FetchContent 의존성과 충돌 가능성.
llama.cpp가 같은 이름의 dep을 선언했다면 CMake 캐시 충돌 우려.
실제 빌드 테스트 전 확인 권장.

---

## curl 테스트 커맨드

```bash
# 서버 시작
./llm-runtime --serve 8080 model.gguf

# 스트리밍 요청 (-N = --no-buffer, SSE에 필수)
curl -N -X POST http://localhost:8080/generate \
  -H "Content-Type: application/json" \
  -d '{"prompt":"Explain DNA replication"}'

# 예상 출력:
# event: token
# data: {"text":"DNA"}
#
# event: token
# data: {"text":" replication"}
#
# ...
# event: done
# data: {}
```
