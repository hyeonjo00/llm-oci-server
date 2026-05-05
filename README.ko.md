# llama.cpp 로컬 LLM 서버

[English](README.md) | [한국어](README.ko.md) | [日本語](README.ja.md)

이 프로젝트는 llama.cpp, GGUF 모델, Docker 호환 컨테이너, OCI 스타일 네트워크 노출을 기반으로 한 자체 호스팅 LLM 서버를 문서화하고 실제 실행 증거로 검증한다. 또한 architect -> implementer -> reviewer 루프로 구축된 custom C++ runtime의 개발 이력도 보존한다.

## 1. Overview

이 시스템은 GGUF 파일에서 로컬 언어 모델을 실행하고 HTTP로 공개한다. 현재의 실제 실행 증거는 다음 URL에서 접근 가능한 llama.cpp `llama-server` 인스턴스에서 생성되었다.

```text
http://140.245.67.57:8080/#/
```

검증된 서버는 다음을 제공한다.

- 브라우저에서 접근 가능한 Web UI.
- llama-server frontend를 제공하는 root HTTP endpoint.
- inference를 위한 `/completion` API endpoint.
- 모델을 `/models/model.gguf`로 mount하는 Docker 호환 배포.

이 저장소에는 `llm-runtime/` 아래에 custom C++ runtime도 포함되어 있다. 이 runtime은 SSE `/generate` endpoint, `EnginePool`, RAII lease 관리, llama.cpp bridge를 구현한다. `llm-runtime/_workspace_prev11/`의 개발 로그는 아래 engineering workflow 섹션의 ground truth로 취급한다.

## 2. Language Versions

English README가 source of truth다. Korean 및 Japanese README는 같은 구조를 따르며 동일한 기술적 세부사항을 유지한다.

- [English](README.md)
- [한국어](README.ko.md)
- [日本語](README.ja.md)

## 3. System Architecture

실행된 서버 경로는 upstream llama.cpp의 `llama-server`다. mounted GGUF 모델을 로드하고, `0.0.0.0:8080`에 bind하며, Web UI를 제공하고 JSON inference request를 수락한다.

```mermaid
graph TD
    Browser[Browser Web UI] --> Server[llama-server HTTP API]
    Curl[curl client] --> Server
    Server --> Slots[llama-server slots]
    Slots --> Context[llama_context]
    Context --> Sampler[Sampler chain]
    Sampler --> Model[(GGUF model /models/model.gguf)]
    Server --> Response[JSON or Web UI response]
```

`llm-runtime/`의 custom runtime은 더 엄격한 내부 계층을 갖는다.

```text
main.cpp
  -> server/server.cpp          HTTP + SSE streaming
  -> server/engine_pool.cpp     worker checkout and RAII Lease
  -> core/inference_engine.cpp  C++ facade and PIMPL
  -> bindings/llama_wrapper.cpp llama.cpp C ABI bridge
```

## 4. Container and Deployment Model

배포 모델은 runtime image와 model artifact를 분리한다.

```text
Host / OCI VM
  ~/models/model.gguf
  Docker or Podman
    llama-server-run
      /app/llama-server
      /models/model.gguf
      0.0.0.0:8080
```

모델은 image 안에 복사하지 않고 mount한다. 이 선택은 image를 작게 유지하고, rebuild 없이 모델을 교체할 수 있게 하며, 큰 model artifact를 provisioned storage에 두는 OCI 스타일 운영과도 잘 맞는다.

public access에는 세 계층이 필요하다.

| Layer | Requirement |
|---|---|
| Server process | `--host 0.0.0.0 --port 8080` |
| Container runtime | `-p 0.0.0.0:8080:8080` |
| OCI network | TCP 8080 allowed by host firewall and VCN security rules |

## 5. Real Execution Evidence

저장소에는 mock output이 아니라 실제 실행에서 생성된 증거가 포함되어 있다.

| Evidence | File |
|---|---|
| Server startup logs | `docs/screenshots/server_running.txt` |
| API request command | `docs/screenshots/api_request.txt` |
| API response | `docs/screenshots/api_response.txt` |
| Server screenshot rendering | `docs/screenshots/server_running.png` |
| API request screenshot rendering | `docs/screenshots/api_request.png` |
| API response screenshot rendering | `docs/screenshots/api_response.png` |
| Live Web UI screenshot | `docs/screenshots/web_ui.png` |

서버 로그 증거에는 다음이 포함된다.

```text
main: model loaded
main: server is listening on http://0.0.0.0:8080
```

prompt `Hello`로부터 생성된 실제 `/completion` 응답에는 다음 내용이 포함되었다.

```text
, world! How can I modify the code to calculate the distance between a point and a circle?
```

## 6. API Usage

llama.cpp server는 `/completion`을 노출한다.

```bash
curl http://127.0.0.1:8080/completion \
  -H "Content-Type: application/json" \
  -d '{
    "prompt": "Hello",
    "n_predict": 30
  }'
```

응답은 JSON이며 generated `content`, token count, model name, stop reason, timing data를 포함한다.

검증된 응답은 다음 값을 보고했다.

| Metric | Value |
|---|---:|
| Prompt tokens | 2 |
| Predicted tokens | 21 |
| Prompt throughput | 49.88 tokens/sec |
| Prediction throughput | 33.12 tokens/sec |

## Web Interface

시스템은 브라우저에서 접근 가능한 UI도 제공한다.

```text
http://140.245.67.57:8080/#/
```

사용자는 페이지를 열고 message composer에 prompt를 입력할 수 있으며, 필요하면 file upload를 수행하고, 로드된 `model.gguf`를 선택한 뒤 같은 llama-server process를 통해 request를 제출할 수 있다.

### UI Overview

![Web UI](docs/screenshots/web_ui.png)

### Example Interaction

![Interaction](docs/screenshots/web_ui_interaction.png)

## 8. Screenshots

![Server Running](docs/screenshots/server_running.png)

![API Request](docs/screenshots/api_request.png)

![API Response](docs/screenshots/api_response.png)

## 9. Technical Whitepapers

상세 whitepaper는 다음에 있다.

- [English whitepaper](docs/whitepaper_en.md)
- [Korean whitepaper](docs/whitepaper_ko.md)

whitepaper에는 architecture diagram, execution flow, containerization strategy, inference pipeline, networking, failure analysis, performance notes, trade-offs가 포함된다.

## 10. Failure Cases and Debugging Notes

검증 중 발생한 실제 failure는 운영 edge case를 설명하기 위해 보존했다.

| Failure | Cause | Resolution |
|---|---|---|
| Docker API unavailable | Docker Desktop engine was not running | Started Docker Desktop headlessly enough for Docker API access |
| Docker API permission denied | Windows named-pipe access required elevation | Reran Docker commands with elevated execution |
| `llama-server:latest` missing | Image was not present locally | Built a real `llama-server` image from checked-in llama.cpp source |
| `docker run --replace` failed | Docker 29.4.1 does not accept Podman-style `--replace` | Used Docker-compatible `docker rm -f` followed by `docker run` |
| PowerShell JSON quoting broke curl body | Inline JSON lost quotes | Used a properly escaped `cmd.exe` curl command |
| Browser screenshot proxy failure risk | Environment proxy pointed to `127.0.0.1:9` | Cleared proxy variables and used headless Chrome with `--no-proxy-server` |

이 문제들은 표면적인 문제가 아니다. 재현 가능한 deployment path와 특정 shell 및 특정 machine에서만 동작하는 README의 차이를 만든다.

## 11. Limitations and Trade-offs

| Area | Current state | Trade-off |
|---|---|---|
| Authentication | No built-in authentication in the exposed llama-server UI/API | Simple local access, unsafe for public internet without a reverse proxy |
| TLS | Not terminated by llama-server in this setup | Keep inference process simple; terminate TLS at nginx/Caddy/OCI load balancer |
| CPU inference | Portable and inexpensive | Lower throughput than GPU-backed inference |
| Mounted model | Operationally flexible | Requires correct host path and permissions |
| Docker vs Podman | Command flags differ | Documentation must distinguish Docker-compatible and Podman-specific flags |
| Custom runtime vs upstream server | Both exist in repository context | Upstream llama-server powers `/completion`; custom runtime demonstrates SSE `/generate` and worker-pool design |

### 12. Engineering Workflow & Iterative Development

이 프로젝트는 한 번에 생성된 code dump가 아니다. `llm-runtime/_workspace_prev11/`의 개발 로그는 move-only inference worker lease를 보유한 상태로 SSE response를 안전하게 stream하기 위해 architect -> implementer -> reviewer 루프가 적용되었음을 보여준다.

#### Architect phase: ownership mismatch 식별

`01_architect_design.md`는 핵심 design failure를 식별한다. `cpp-httplib::set_chunked_content_provider`는 content provider를 `std::function`으로 저장한다. `std::function`은 copy-constructible callable을 요구한다. 원래 방향은 `EnginePool::Lease`를 직접 capture하는 방식이었다.

```cpp
[lease = std::move(lease), prompt, max_tokens](...) mutable { ... }
```

lease는 move-only RAII object이므로 이 설계는 자연스러워 보였다. 그러나 callback boundary에서는 틀렸다. cpp-httplib 내부 callback wrapper는 callable을 copy할 수 있다. move-only capture는 compilation failure를 만들거나 unsafe lifetime workaround를 유도한다.

Architect는 lease를 한 번만 `std::shared_ptr<EnginePool::Lease>`로 move한 뒤 shared pointer를 capture하는 방식을 선택했다.

```cpp
auto lease_ptr = std::make_shared<EnginePool::Lease>(std::move(lease));
[lease_ptr, prompt, max_tokens](...) mutable { ... }
```

trade-off는 명확하다. `shared_ptr`는 작은 heap allocation과 reference count를 추가하지만 provider를 copyable하게 만들고 실제 `Lease` object는 하나만 유지한다. 마지막 callback copy가 파괴되면 `Lease` destructor가 worker를 pool에 반환한다.

같은 설계 단계에서 pool availability tracking의 `std::vector<bool>`도 제거되었다. `vector<bool>`은 특수화된 bitset 유사 container이며 `operator[]`가 일반 `bool&`가 아니라 proxy object를 반환한다. `std::vector<std::uint8_t>`로 교체함으로써 mutex로 보호되는 state를 inspect하고 추론하기 쉬워졌다.

#### Implementer phase: 가장 작은 유효 변경 적용

`02_implementer_notes.md`는 구현 내용을 모호한 "fixed streaming"이 아니라 구체적으로 기록한다.

- `server/server.cpp`에 `#include <memory>` 추가.
- 503 pool-exhaustion branch 이후 `std::make_shared<EnginePool::Lease>(std::move(lease))` 삽입.
- lambda capture를 move-only `lease`에서 copyable `lease_ptr`로 변경.
- `lease.engine()` 호출을 `lease_ptr->engine()`으로 변경.
- `server/engine_pool.h`에 `#include <cstdint>` 추가.
- `std::vector<bool>`를 `std::vector<std::uint8_t>`로 변경.
- 기존 `engine_pool.cpp` assignment가 `0` / `1` semantics로 계속 동작함을 확인.

이는 통제된 구현의 좋은 예다. 변경 범위는 좁고 ownership model은 유지되며, reviewer가 의도된 차이와 우발적 편집을 구분할 수 있는 notes가 남아 있다.

#### Reviewer phase: fix 승인, warning 보존

`03_reviewer_report.md`는 critical 또는 major finding 없이 변경을 승인했지만, 무조건적인 rubber stamp는 아니었다. 세 가지 warning을 기록했다.

1. lambda에 `mutable`이 남아 있지만 captured values는 수정되지 않는다. 해롭지는 않지만 존재하지 않는 mutation을 암시하므로 misleading하다.
2. cpp-httplib의 `ContentProviderAdapter`는 provider를 내부에서 copy한다. copyability 문제가 이론적 문제가 아님을 설명하기 위해 기록했다.
3. timeout, done, error event의 마지막 `sink.write()` 일부가 return value를 무시했다. RAII가 lease를 해제하므로 반드시 leak으로 이어지는 것은 아니지만, stream 종료 직전 client disconnect 진단을 약하게 만든다.

review checklist는 미묘한 failure mode도 검증했다.

- provider lambda는 copy-constructible이다.
- lease는 정확히 한 번 release된다.
- 503 branch의 empty lease는 아무것도 release하지 않는다.
- `std::move` 전에 `available()`이 확인된다.
- `uint8_t` availability flag는 기존 checkout/release logic과 호환된다.
- exception, timeout, client disconnect에서도 RAII release가 동작한다.

#### Postmortem: system이 어떻게 개선되었는가

중요한 개선은 최종 코드만이 아니다. engineering loop 자체다.

- Architect는 move-only C++ ownership과 copy-based callback storage가 충돌하는 abstraction boundary를 찾았다.
- Implementer는 server 전체를 redesign하지 않고 targeted patch를 적용했다.
- Reviewer는 normal execution과 cleanup path를 모두 검증했다.
- Warning은 report를 깔끔하게 보이게 만들기 위해 지워지지 않고 future cleanup을 위해 보존되었다.

이 루프는 inference server의 reliability를 직접 개선한다. worker lease bug는 단순한 local defect가 아니다. 부하 상황에서는 stuck worker, double release, pool corruption, 503 storm이 될 수 있다. ownership, callback copyability, timeout behavior, disconnect behavior를 written artifact로 강제함으로써 프로젝트는 "token을 stream한다"에서 "pool invariant를 유지하면서 token을 stream한다"로 진화했다.

이 README의 Docker 및 Web UI evidence에도 같은 사고방식을 적용했다. failed command, proxy issue, shell quoting bug를 포함한 이유는 실제 deployment work에 그런 edge가 포함되기 때문이다. documentation은 원하는 path와 실제로 마주친 failure mode를 모두 기록한다.

### Engineering Story

이 프로젝트는 실용적인 제약에서 시작했다. 외부 API로 prompt를 보내지 않고, commodity cloud infrastructure 위에서, 내가 통제하는 LLM을 실행하는 것이 목표였다. 목표는 demo script가 아니었다. 실제 GGUF 모델을 로드하고, container boundary를 통과하고, HTTP access를 제공하며, cloud network나 container runtime이 계획과 다르게 동작할 때 진단 가능해야 했다.

첫 번째 문제는 model code가 아니라 infrastructure에서 나왔다. Oracle Linux에서는 Unix file permission이 맞아 보여도 SELinux가 container의 host-mounted model directory 접근을 막을 수 있다. 운영상의 해결책은 Podman `:Z` mount suffix다. 이는 volume을 container에 맞게 relabel한다. 완벽한 binary가 있어도 model을 읽지 못하면 model server는 down 상태이기 때문에 중요한 세부사항이다.

두 번째 문제는 Podman vs Docker mismatch였다. 배포 대상은 Podman-compatible semantics를 사용하지만 local verification은 Docker Desktop에서 수행되었다. `docker run --replace`는 Docker 29.4.1에서 실패했다. Docker가 그 Podman-style flag를 허용하지 않기 때문이다. 해결은 명령이 성공했다고 꾸미는 것이 아니라 divergence를 문서화하고, 같은 container name, port mapping, volume, image, server arguments를 유지한 채 Docker-compatible sequence인 `docker rm -f` 후 `docker run`을 사용하는 것이었다.

세 번째 문제는 ENTRYPOINT/CMD boundary였다. container image는 executable을 고정하되 runtime arguments는 override 가능해야 한다. 올바른 pattern은 server binary를 `ENTRYPOINT`에 두고 default arguments를 `CMD`에 두는 것이다. 이를 잘못 합치면 사용자는 model path를 깔끔하게 override할 수 없거나, arguments가 아니라 executable 자체를 실수로 교체하게 된다.

네 번째 문제는 OCI networking이었다. process 내부에서 listen하는 것과 외부에서 reachable한 것은 다르다. server는 `0.0.0.0`에 bind해야 하고, container runtime은 `0.0.0.0:8080:8080`을 publish해야 하며, host firewall과 OCI VCN security rules가 TCP 8080 ingress를 허용해야 한다. 어느 한 layer에서 실패해도 "server is down"처럼 보이므로 layer별로 분리해서 확인해야 한다.

다섯 번째 문제는 C++ runtime 내부에 있었다. move-only `EnginePool::Lease`가 cpp-httplib의 copyable `std::function` callback boundary와 충돌했다. 이는 위에서 설명한 multi-agent review loop로 해결되었다. ownership mismatch를 식별하고, narrow `shared_ptr<Lease>` capture fix를 적용하고, `vector<bool>` proxy state를 제거하고, release paths를 검증했다.

### Why This Project Matters

local LLM deployment가 중요한 이유는 inference가 더 이상 application concern만이 아니기 때문이다. data locality, network exposure, model artifact management, CPU/GPU economics, operational reproducibility가 모두 system이 실제로 usable한지 결정한다.

이 저장소는 그 layer들을 하나로 묶는다. model format, runtime process, container packaging, cloud networking, API interaction, Web UI, screenshots, failure history를 한 곳에서 보여준다. project가 portfolio-worthy한 이유는 규모가 커서가 아니라 "model runs on my laptop"과 "service is reachable, observable, and explainable" 사이에서 발생하는 engineering을 보여주기 때문이다.

핵심 가치는 reproducibility다. documentation은 successful path만 보여주지 않는다. 실행을 막았던 정확한 failure와 이를 해결한 command 또는 design change를 기록한다. 그래서 이 프로젝트는 future deployment를 위한 reference이자 실제 infrastructure work의 credible evidence가 된다.

### What I Learned

- System design: clean boundary는 API vs implementation만이 아니라 process, container, model artifact, network, client behavior까지 포함한다.
- Container debugging: model volume access, entrypoint semantics, Docker/Podman flag differences는 first-order deployment risk다.
- Infrastructure debugging: OCI access는 application listener, container port publishing, host firewall, VCN ingress rules를 함께 추론해야 한다.
- C++ ownership: RAII는 callback lifetime과 copy semantics를 library boundary에서 이해할 때만 제대로 동작한다.
- Verification discipline: screenshots, curl outputs, logs는 hand-written summary보다 real execution에서 생성될 때 더 강한 documentation이 된다.
- Multi-agent workflow: architecture, implementation, review를 분리하면 각 단계가 나중에 audit 가능한 artifact를 남기기 때문에 system quality가 올라간다.
