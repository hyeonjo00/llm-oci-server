# 설계 문서: HTTP + SSE Server (STEP 3)

## 컴포넌트 구조

```
main.cpp
  ├─ CLI 모드: argc==2, engine.generate_stream(prompt, lambda)
  └─ 서버 모드: argc==4, --serve <port> <model>
       └─ SseServer(engine).listen("0.0.0.0", port)

server/server.h   — SseServer 선언 (httplib 미노출)
server/server.cpp — httplib + nlohmann/json 구현 (PIMPL)

InferenceEngine   — 변경 없음
llama_wrapper.cpp — 변경 없음
```

## 동시성 모델

`Impl::inference_mutex` — 내용 공급자(content provider) 콜백에서 취득.
요청 핸들러가 아닌 content provider에서 잠그는 이유:
핸들러는 JSON 검증만 하고 즉시 반환해야 함. 실제 블로킹 추론은 content provider에서.

```
요청 핸들러 (빠름):
  parse JSON → validate → set headers → set_chunked_content_provider(lambda)
  (반환, 다음 요청 수신 가능)

Content provider (블로킹):
  lock(inference_mutex)       ← 직렬화
  engine.generate_stream(...)
  sink.write(token events)
  sink.write(done event)
  sink.done()
```

## SSE 포맷

```
event: token
data: {"text":"Hello"}

event: token
data: {"text":" world"}

event: done
data: {}

event: error
data: {"message":"..."}
```

`sse_event(name, json)` 헬퍼가 `"event: NAME\ndata: JSON\n\n"` 생성.
nlohmann/json이 토큰 텍스트의 `"`, `\`, 제어문자를 이스케이프한다.

## 토큰 소유권

```
engine.generate_stream callback:
  [&sink](std::string token)   ← 소유된 std::string
    nlohmann::json{"text": std::move(token)}  ← token 이동
    sse_event 문자열 구성 → sink.write()
    (token, json 지역 소멸)
```

`string_view` 미사용, raw pointer 미저장.

## 의존성

- `cpp-httplib v0.18.3`: FetchContent, `httplib::httplib` 타겟
- `nlohmann/json v3.11.3`: FetchContent, `nlohmann_json::nlohmann_json` 타겟
- `Threads::Threads`: `find_package(Threads REQUIRED)`

## 변경 파일

| 파일 | 작업 |
|------|------|
| `CMakeLists.txt` | FetchContent 추가, server/server.cpp 소스 추가, 링크 |
| `server/server.h` | SseServer 선언 (신규) |
| `server/server.cpp` | 구현 (신규) |
| `main.cpp` | `--serve` 분기 추가 |
| `inference_engine.h/cpp` | 변경 없음 |
| `llama_wrapper.cpp` | 변경 없음 |
