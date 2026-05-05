# Technical Whitepaper: Production Local LLM Serving with llama.cpp, OCI, and Containerized GGUF Models

## 1. System Overview

This project deploys a self-hosted LLM server using llama.cpp, a mounted GGUF model, a Docker/Podman-compatible container boundary, and OCI-style external access. The live system exposes both a browser UI and an HTTP inference API. Real execution evidence is stored under `docs/screenshots/`, including server startup logs, API request/response transcripts, terminal-rendered screenshots, and a headless-browser capture of the Web UI.

The verified live Web UI is reachable at:

```text
http://140.245.67.57:8080/#/
```

The executed model path is `/models/model.gguf`, and the real server logs show:

```text
main: model loaded
main: server is listening on http://0.0.0.0:8080
```

### Web Interface

The system provides a browser-accessible llama-server UI. Users can type prompts, submit them to the loaded `model.gguf`, and inspect model interaction through the same server process that powers the HTTP API.

![Web UI](screenshots/web_ui.png)

### Interactive Interface

The Web UI supports a complete user query flow: the user enters a prompt in the message composer, submits it through the browser, llama-server routes the request to an inference slot, and the generated response is rendered back into the chat view with generation metadata. The captured interaction used the prompt `Explain what this LLM server does in one paragraph.` and waited for the model response to finish before taking the screenshot. The visible result includes the user prompt, the real generated answer, token count, generation time, and tokens-per-second measurement.

![Interaction](screenshots/web_ui_interaction.png)

## 2. Architecture Design

The production path is upstream llama.cpp `llama-server`: it loads the GGUF model, allocates llama.cpp context and slots, binds to `0.0.0.0:8080`, serves static Web UI assets, and accepts `/completion` requests.

The repository also contains a custom C++ runtime under `llm-runtime/`. That runtime is important architecturally because it documents a lower-level design: `SseServer`, `EnginePool`, `InferenceEngine`, and `llama_wrapper.cpp`. The `_workspace_prev11` logs describe how ownership and callback lifetime issues were resolved in that implementation.

### Diagram 1: System Architecture

```mermaid
graph TD
    Client[Browser or curl client] --> OCI_VM[OCI VM / public endpoint]
    OCI_VM --> Podman[Podman or Docker-compatible runtime]
    Podman --> Llama[llama.cpp llama-server]
    Llama --> Model[(GGUF model: /models/model.gguf)]
```

This diagram reflects the real deployment boundary. Clients do not call llama.cpp directly; they reach an OCI-hosted endpoint. The host runtime forwards traffic to a containerized llama-server process, and llama.cpp reads a mounted GGUF model file.

## 3. Execution Flow

The verified flow is:

1. Start a containerized `llama-server`.
2. Mount the host model directory into `/models`.
3. Start llama.cpp with `-m /models/model.gguf --host 0.0.0.0 --port 8080`.
4. Wait for `model loaded`.
5. Confirm `server is listening on http://0.0.0.0:8080`.
6. Verify root HTTP response.
7. Submit `/completion` JSON.
8. Capture generated text and timing data.

### Diagram 2: Request Flow

```mermaid
graph LR
    User[User prompt] --> HTTP_API[HTTP API: POST /completion]
    HTTP_API --> Inference[llama.cpp inference slot]
    Inference --> Model[(Mounted GGUF model)]
    Model --> Response[JSON response: content + timings]
```

The real captured request used prompt `Hello` and `n_predict: 30`. The response included generated content, `tokens_predicted`, `tokens_evaluated`, stop status, sampler settings, and timing metrics.

## 4. Containerization Strategy

The runtime image and model artifact are intentionally separated. The image contains the server binary and shared libraries. The model remains on host storage and is mounted at runtime.

### Diagram 3: Container Boundary

```mermaid
graph TD
    Host[Host / OCI VM filesystem and network] --> Container[llama-server-run container]
    Host --> ModelDir[Host model directory: ~/models]
    Container --> Server[llama-server process]
    Container --> Model[/models/model.gguf mount]
    Server --> Model
```

The container boundary isolates the runtime but not the model artifact. That is the right trade-off for operations: the image remains reproducible, while the model can be replaced without rebuilding.

Key container decisions:

- Use `ENTRYPOINT` for the server binary and `CMD` for default arguments when packaging the custom runtime.
- Mount models instead of copying them into images.
- Use `:Z` on Podman/SELinux systems so the container can read the model volume.
- Treat Docker and Podman as compatible but not identical; `--replace` is Podman-style and failed under Docker 29.4.1.

## 5. Model Loading & Inference Pipeline

The real server log identified the loaded model as `tinyllama_tinyllama-1.1b-chat-v1.0`, GGUF V3, Q4_K - Medium, with 1.10B parameters.

| Runtime observation | Value |
|---|---:|
| Context window | 2048 tokens |
| Server slots | 4 |
| CPU mapped model buffer | 636.18 MiB |
| CPU repack buffer | 455.06 MiB |
| CPU KV buffer | 44.00 MiB |
| CPU compute buffer | 70.50 MiB |

The `/completion` response for prompt `Hello` generated:

```text
, world! How can I modify the code to calculate the distance between a point and a circle?
```

## 6. Networking & External Access

External access requires the process, container runtime, host firewall, and OCI VCN to agree.

| Layer | Requirement |
|---|---|
| llama-server | `--host 0.0.0.0 --port 8080` |
| Container runtime | `-p 0.0.0.0:8080:8080` |
| Host OS | TCP 8080 allowed |
| OCI VCN | Ingress rule for TCP 8080 |

The live Web UI screenshot proves browser-level access to the server. The curl transcripts prove API-level access and real generation.

## 7. Multi-Agent Development Workflow

The files under `llm-runtime/_workspace_prev11/` are ground truth for the engineering workflow:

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

The architect identified that `cpp-httplib::set_chunked_content_provider` stores a copyable `std::function`, while `EnginePool::Lease` is intentionally move-only. Directly capturing the lease would make the provider non-copyable:

```cpp
[lease = std::move(lease), prompt, max_tokens](...) mutable { ... }
```

The selected design moved the lease once into `std::shared_ptr<EnginePool::Lease>` and captured that pointer. This added a small allocation but preserved a single underlying RAII lease object and made the callback copyable.

The implementer applied the narrow patch: add `<memory>`, create `lease_ptr` after the 503 branch, capture `lease_ptr`, call `lease_ptr->engine()`, add `<cstdint>`, and replace `std::vector<bool>` with `std::vector<std::uint8_t>`.

The reviewer approved the fix but preserved warnings: unnecessary `mutable`, cpp-httplib internally copying the provider, and the need to check final `sink.write()` return values for timeout/done/error paths. The review also verified single release, safe empty-lease behavior, correct move order, and RAII cleanup through timeout, exception, and client disconnect paths.

## 8. Failure Cases & Debugging

The project records real failures because they are part of production engineering:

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

The debugging loop reflects the project history. Failures were not hidden; they were converted into repeatable checks and documentation.

## 9. Performance Analysis

The real `/completion` response reported:

| Metric | Value |
|---|---:|
| Prompt tokens | 2 |
| Prompt time | 40.1 ms |
| Prompt throughput | 49.88 tokens/sec |
| Predicted tokens | 21 |
| Prediction time | 634.019 ms |
| Prediction throughput | 33.12 tokens/sec |

This is not a full benchmark. It is execution evidence showing that token generation happened inside the running server with the mounted model.

## 10. Limitations & Trade-offs

| Area | Limitation | Trade-off |
|---|---|---|
| Security | llama-server is exposed without built-in auth | Simple validation, requires reverse proxy for production |
| TLS | Not terminated in llama-server | Keep inference simple; terminate at Caddy/nginx/OCI LB |
| CPU inference | Lower peak throughput than GPU | Portable and lower cost |
| Mounted model | Requires correct host path and labels | Enables model swaps without rebuild |
| Docker vs Podman | Similar but not identical CLIs | Documentation must record both paths |
| Custom runtime vs upstream server | Two server paths exist | Upstream powers `/completion`; custom runtime documents SSE and worker-pool design |

The production value of this project is not only that llama.cpp runs. It is that the repository captures the deployment boundary, real evidence, debugging history, and engineering review process needed to make a local LLM service explainable and reproducible.
