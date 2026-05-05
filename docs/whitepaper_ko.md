# 기술 백서: llama.cpp, OCI, 컨테이너화된 GGUF 모델을 이용한 프로덕션형 로컬 LLM 서빙

## 1. System Overview

이 프로젝트는 llama.cpp, mounted GGUF model, Docker/Podman-compatible container boundary, OCI-style external access를 사용해 self-hosted LLM server를 배포한다. live system은 browser UI와 HTTP inference API를 모두 제공한다. 실제 실행 증거는 `docs/screenshots/` 아래에 있으며 server startup logs, API request/response transcripts, terminal-rendered screenshots, headless-browser Web UI capture를 포함한다.

검증된 live Web UI:

```text
http://140.245.67.57:8080/#/
```

실행된 model path는 `/models/model.gguf`이며 real server logs는 다음을 보여준다.

```text
main: model loaded
main: server is listening on http://0.0.0.0:8080
```

### Web Interface

이 시스템은 browser-accessible llama-server UI를 제공한다. 사용자는 prompt를 입력하고, loaded `model.gguf`에 request를 submit하며, HTTP API와 동일한 server process를 통해 model interaction을 수행한다.

![Web UI](screenshots/web_ui.png)

### Interactive Interface

Web UI는 complete user query flow를 지원한다. 사용자가 message composer에 prompt를 입력하고 browser에서 submit하면, llama-server는 request를 inference slot으로 routing하고 generated response를 chat view에 generation metadata와 함께 렌더링한다. 캡처된 interaction은 `Explain what this LLM server does in one paragraph.` prompt를 사용했으며, model response가 완료될 때까지 기다린 뒤 screenshot을 촬영했다. 화면에는 user prompt, 실제 generated answer, token count, generation time, tokens-per-second measurement가 포함된다.

![Interaction](screenshots/web_ui_interaction.png)

## 2. Architecture Design

production path는 upstream llama.cpp `llama-server`다. 이 server는 GGUF model을 load하고, llama.cpp context와 slots를 allocate하며, `0.0.0.0:8080`에 bind하고, static Web UI assets를 serve하며, `/completion` requests를 수락한다.

저장소에는 `llm-runtime/` 아래 custom C++ runtime도 있다. 이 runtime은 `SseServer`, `EnginePool`, `InferenceEngine`, `llama_wrapper.cpp`라는 lower-level design을 문서화하기 때문에 architecture 측면에서 중요하다. `_workspace_prev11` logs는 이 implementation에서 ownership 및 callback lifetime 문제가 어떻게 해결되었는지 설명한다.

### Diagram 1: System Architecture

```mermaid
graph TD
    Client[Browser or curl client] --> OCI_VM[OCI VM / public endpoint]
    OCI_VM --> Podman[Podman or Docker-compatible runtime]
    Podman --> Llama[llama.cpp llama-server]
    Llama --> Model[(GGUF model: /models/model.gguf)]
```

이 diagram은 실제 deployment boundary를 반영한다. client는 llama.cpp를 직접 호출하지 않고 OCI-hosted endpoint에 접근한다. host runtime은 traffic을 containerized llama-server process로 전달하고, llama.cpp는 mounted GGUF model file을 읽는다.

## 3. Execution Flow

검증된 flow:

1. containerized `llama-server`를 시작한다.
2. host model directory를 `/models`로 mount한다.
3. `-m /models/model.gguf --host 0.0.0.0 --port 8080`로 llama.cpp를 시작한다.
4. `model loaded`를 기다린다.
5. `server is listening on http://0.0.0.0:8080`을 확인한다.
6. root HTTP response를 검증한다.
7. `/completion` JSON을 submit한다.
8. generated text와 timing data를 capture한다.

### Diagram 2: Request Flow

```mermaid
graph LR
    User[User prompt] --> HTTP_API[HTTP API: POST /completion]
    HTTP_API --> Inference[llama.cpp inference slot]
    Inference --> Model[(Mounted GGUF model)]
    Model --> Response[JSON response: content + timings]
```

실제 captured request는 prompt `Hello`와 `n_predict: 30`을 사용했다. response는 generated content, `tokens_predicted`, `tokens_evaluated`, stop status, sampler settings, timing metrics를 포함했다.

## 4. Containerization Strategy

runtime image와 model artifact는 의도적으로 분리되어 있다. image는 server binary와 shared libraries를 포함한다. model은 host storage에 남고 runtime에 mount된다.

### Diagram 3: Container Boundary

```mermaid
graph TD
    Host[Host / OCI VM filesystem and network] --> Container[llama-server-run container]
    Host --> ModelDir[Host model directory: ~/models]
    Container --> Server[llama-server process]
    Container --> Model[/models/model.gguf mount]
    Server --> Model
```

container boundary는 runtime을 격리하지만 model artifact는 image에 넣지 않는다. 이는 운영상 올바른 trade-off다. image는 reproducible하게 유지되고, model은 rebuild 없이 교체할 수 있다.

주요 container decisions:

- custom runtime packaging에서는 server binary를 `ENTRYPOINT`에 두고 default arguments를 `CMD`에 둔다.
- model은 image에 복사하지 않고 mount한다.
- Podman/SELinux system에서는 container가 model volume을 읽을 수 있도록 `:Z`를 사용한다.
- Docker와 Podman은 compatible하지만 identical하지 않다. `--replace`는 Podman-style이며 Docker 29.4.1에서는 실패했다.

## 5. Model Loading & Inference Pipeline

real server log는 loaded model을 `tinyllama_tinyllama-1.1b-chat-v1.0`, GGUF V3, Q4_K - Medium, 1.10B parameters로 식별했다.

| Runtime observation | Value |
|---|---:|
| Context window | 2048 tokens |
| Server slots | 4 |
| CPU mapped model buffer | 636.18 MiB |
| CPU repack buffer | 455.06 MiB |
| CPU KV buffer | 44.00 MiB |
| CPU compute buffer | 70.50 MiB |

prompt `Hello`에 대한 `/completion` response는 다음을 생성했다.

```text
, world! How can I modify the code to calculate the distance between a point and a circle?
```

## 6. Networking & External Access

external access는 process, container runtime, host firewall, OCI VCN이 모두 일치해야 가능하다.

| Layer | Requirement |
|---|---|
| llama-server | `--host 0.0.0.0 --port 8080` |
| Container runtime | `-p 0.0.0.0:8080:8080` |
| Host OS | TCP 8080 allowed |
| OCI VCN | Ingress rule for TCP 8080 |

live Web UI screenshot은 browser-level access를 증명한다. curl transcripts는 API-level access와 real generation을 증명한다.

## 7. Multi-Agent Development Workflow

`llm-runtime/_workspace_prev11/` 아래 파일들은 engineering workflow의 ground truth다.

- `01_architect_design.md`
- `02_implementer_notes.md`
- `03_reviewer_report.md`

### Diagram 4: Multi-Agent Workflow

```mermaid
graph LR
    Architect[Claude Architect: design and failure analysis] --> Implementer[Implementer: targeted code change]
    Implementer --> Reviewer[Codex Reviewer: verification and warnings]
    Reviewer --> Architect
```

Architect는 `cpp-httplib::set_chunked_content_provider`가 copyable `std::function`을 저장하는 반면, `EnginePool::Lease`는 의도적으로 move-only라는 점을 식별했다. lease를 직접 capture하면 provider가 non-copyable이 된다.

```cpp
[lease = std::move(lease), prompt, max_tokens](...) mutable { ... }
```

선택된 design은 lease를 한 번만 `std::shared_ptr<EnginePool::Lease>`로 move하고 그 pointer를 capture하는 것이다. 이는 작은 allocation을 추가하지만, 하나의 underlying RAII lease object를 보존하면서 callback을 copyable하게 만든다.

Implementer는 narrow patch를 적용했다. `<memory>` 추가, 503 branch 이후 `lease_ptr` 생성, `lease_ptr` capture, `lease_ptr->engine()` 호출, `<cstdint>` 추가, `std::vector<bool>`를 `std::vector<std::uint8_t>`로 교체했다.

Reviewer는 fix를 승인했지만 warnings를 보존했다. unnecessary `mutable`, cpp-httplib가 provider를 내부적으로 copy한다는 점, timeout/done/error path에서 final `sink.write()` return values를 check해야 한다는 점이다. review는 single release, safe empty-lease behavior, correct move order, timeout/exception/client disconnect path의 RAII cleanup도 검증했다.

## 8. Failure Cases & Debugging

이 프로젝트는 real failures를 기록한다. 그것이 production engineering의 일부이기 때문이다.

| Failure | Root cause | Resolution |
|---|---|---|
| SELinux model access failure risk | Container volume label mismatch on Oracle Linux | Use Podman `:Z` volume relabeling |
| Docker/Podman mismatch | `docker run --replace` unsupported in Docker 29.4.1 | Use `docker rm -f` then `docker run` for Docker |
| ENTRYPOINT bug risk | Executable and default args can be conflated | Pin binary in `ENTRYPOINT`, defaults in `CMD` |
| OCI networking issue | Process bind, runtime publish, firewall, and VCN are separate | Validate each layer independently |
| PowerShell JSON quoting | Inline JSON body lost quotes | Use escaped `cmd.exe` curl or request files |
| Browser proxy issue | Environment proxy pointed to `127.0.0.1:9` | Clear proxy variables and use `--no-proxy-server` |

### Diagram 5: Debugging Loop

```mermaid
graph TD
    Error[Runtime or integration error] --> Analysis[Analyze logs, command output, and design notes]
    Analysis --> Fix[Apply minimal fix or command correction]
    Fix --> Test[Re-run container, curl, or browser verification]
    Test --> Stable[Stable evidence captured in docs/screenshots]
    Test -->|failure persists| Error
```

debugging loop는 project history를 반영한다. failures는 숨겨지지 않았고 repeatable checks와 documentation으로 전환되었다.

## 9. Performance Analysis

real `/completion` response가 보고한 값:

| Metric | Value |
|---|---:|
| Prompt tokens | 2 |
| Prompt time | 40.1 ms |
| Prompt throughput | 49.88 tokens/sec |
| Predicted tokens | 21 |
| Prediction time | 634.019 ms |
| Prediction throughput | 33.12 tokens/sec |

이는 full benchmark가 아니다. mounted model을 사용하는 running server 내부에서 token generation이 실제로 수행되었음을 보여주는 execution evidence다.

## 10. Limitations & Trade-offs

| Area | Limitation | Trade-off |
|---|---|---|
| Security | llama-server is exposed without built-in auth | Simple validation, requires reverse proxy for production |
| TLS | Not terminated in llama-server | Keep inference simple; terminate at Caddy/nginx/OCI LB |
| CPU inference | Lower peak throughput than GPU | Portable and lower cost |
| Mounted model | Requires correct host path and labels | Enables model swaps without rebuild |
| Docker vs Podman | Similar but not identical CLIs | Documentation must record both paths |
| Custom runtime vs upstream server | Two server paths exist | Upstream powers `/completion`; custom runtime documents SSE and worker-pool design |

이 프로젝트의 production value는 llama.cpp가 실행된다는 사실만이 아니다. local LLM service를 explainable하고 reproducible하게 만들기 위해 필요한 deployment boundary, real evidence, debugging history, engineering review process를 repository에 함께 남긴다는 점이다.
