# llama.cpp Local LLM Server

[English](README.md) | [한국어](README.ko.md) | [日本語](README.ja.md)

This project documents and verifies a self-hosted LLM server based on llama.cpp, GGUF models, Docker-compatible containers, and OCI-style network exposure. It also preserves the engineering history of a custom C++ runtime built with an architect -> implementer -> reviewer loop.

## 1. Overview

The system runs a local language model from a GGUF file and exposes it over HTTP. The current real execution evidence comes from a running llama.cpp `llama-server` instance reachable at:

```text
http://140.245.67.57:8080/#/
```

The verified server provides:

- A browser-accessible Web UI.
- A root HTTP endpoint serving the llama-server frontend.
- A `/completion` API endpoint for inference.
- Docker-compatible deployment with the model mounted as `/models/model.gguf`.

This repository also contains a custom C++ runtime under `llm-runtime/` that implements an SSE `/generate` endpoint, an `EnginePool`, RAII lease management, and a llama.cpp bridge. The development logs in `llm-runtime/_workspace_prev11/` are treated as ground truth for the engineering workflow section below.

## 2. Language Versions

The English README is the source of truth. The Korean and Japanese READMEs follow the same structure and preserve the same technical details:

- [English](README.md)
- [한국어](README.ko.md)
- [日本語](README.ja.md)

## 3. System Architecture

The executed server path is upstream llama.cpp `llama-server`. It loads a mounted GGUF model, binds to `0.0.0.0:8080`, serves a Web UI, and accepts JSON inference requests.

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

The custom runtime architecture in `llm-runtime/` has a stricter internal layering:

```text
main.cpp
  -> server/server.cpp          HTTP + SSE streaming
  -> server/engine_pool.cpp     worker checkout and RAII Lease
  -> core/inference_engine.cpp  C++ facade and PIMPL
  -> bindings/llama_wrapper.cpp llama.cpp C ABI bridge
```

## 4. Container and Deployment Model

The deployment model keeps the runtime image separate from the model artifact.

```text
Host / OCI VM
  ~/models/model.gguf
  Docker or Podman
    llama-server-run
      /app/llama-server
      /models/model.gguf
      0.0.0.0:8080
```

The model is mounted instead of copied into the image. That choice keeps the image smaller, allows model swaps without rebuilding, and matches OCI-style operations where large model artifacts live on provisioned storage.

The required public access path has three layers:

| Layer | Requirement |
|---|---|
| Server process | `--host 0.0.0.0 --port 8080` |
| Container runtime | `-p 0.0.0.0:8080:8080` |
| OCI network | TCP 8080 allowed by host firewall and VCN security rules |

## 5. Real Execution Evidence

The repository includes generated evidence from real execution, not mock output.

| Evidence | File |
|---|---|
| Server startup logs | `docs/screenshots/server_running.txt` |
| API request command | `docs/screenshots/api_request.txt` |
| API response | `docs/screenshots/api_response.txt` |
| Server screenshot rendering | `docs/screenshots/server_running.png` |
| API request screenshot rendering | `docs/screenshots/api_request.png` |
| API response screenshot rendering | `docs/screenshots/api_response.png` |
| Live Web UI screenshot | `docs/screenshots/web_ui.png` |

The server log evidence includes:

```text
main: model loaded
main: server is listening on http://0.0.0.0:8080
```

The real `/completion` response generated from prompt `Hello` included:

```text
, world! How can I modify the code to calculate the distance between a point and a circle?
```

## 6. API Usage

The llama.cpp server exposes `/completion`:

```bash
curl http://127.0.0.1:8080/completion \
  -H "Content-Type: application/json" \
  -d '{
    "prompt": "Hello",
    "n_predict": 30
  }'
```

The response is JSON and includes generated `content`, token counts, model name, stop reason, and timing data.

The verified response reported:

| Metric | Value |
|---|---:|
| Prompt tokens | 2 |
| Predicted tokens | 21 |
| Prompt throughput | 49.88 tokens/sec |
| Prediction throughput | 33.12 tokens/sec |

## Web Interface

The system also provides a browser-accessible UI:

```text
http://140.245.67.57:8080/#/
```

Users can open the page, type a prompt into the message composer, optionally upload files, select the loaded `model.gguf`, and submit the request through the same llama-server process.

### UI Overview

![Web UI](docs/screenshots/web_ui.png)

### Example Interaction

![Interaction](docs/screenshots/web_ui_interaction.png)

## 8. Screenshots

![Server Running](docs/screenshots/server_running.png)

![API Request](docs/screenshots/api_request.png)

![API Response](docs/screenshots/api_response.png)

## 9. Technical Whitepapers

Detailed whitepapers are available in:

- [English whitepaper](docs/whitepaper_en.md)
- [Korean whitepaper](docs/whitepaper_ko.md)

They include architecture diagrams, execution flow, containerization strategy, inference pipeline, networking, failure analysis, performance notes, and trade-offs.

## 10. Failure Cases and Debugging Notes

Real failures encountered during verification were retained because they explain the operational edge cases:

| Failure | Cause | Resolution |
|---|---|---|
| Docker API unavailable | Docker Desktop engine was not running | Started Docker Desktop headlessly enough for Docker API access |
| Docker API permission denied | Windows named-pipe access required elevation | Reran Docker commands with elevated execution |
| `llama-server:latest` missing | Image was not present locally | Built a real `llama-server` image from checked-in llama.cpp source |
| `docker run --replace` failed | Docker 29.4.1 does not accept Podman-style `--replace` | Used Docker-compatible `docker rm -f` followed by `docker run` |
| PowerShell JSON quoting broke curl body | Inline JSON lost quotes | Used a properly escaped `cmd.exe` curl command |
| Browser screenshot proxy failure risk | Environment proxy pointed to `127.0.0.1:9` | Cleared proxy variables and used headless Chrome with `--no-proxy-server` |

These are not cosmetic issues. They are the difference between a reproducible deployment path and a README that only works in one shell on one machine.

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

The project was not produced as a single-pass code dump. The development logs in `llm-runtime/_workspace_prev11/` show a disciplined architect -> implementer -> reviewer loop focused on one concrete defect: safely streaming SSE responses while holding a move-only inference worker lease.

#### Architect phase: identify the ownership mismatch

`01_architect_design.md` identifies the core design failure: `cpp-httplib::set_chunked_content_provider` stores the content provider as a `std::function`. A `std::function` requires a copy-constructible callable. The original direction captured `EnginePool::Lease` directly:

```cpp
[lease = std::move(lease), prompt, max_tokens](...) mutable { ... }
```

That design looked natural because the lease is a move-only RAII object. It was also wrong for this callback boundary: the callback wrapper inside cpp-httplib may copy the callable. A move-only capture would either fail compilation or encourage unsafe lifetime workarounds.

The architect chose to move the lease once into `std::shared_ptr<EnginePool::Lease>` and then capture the shared pointer:

```cpp
auto lease_ptr = std::make_shared<EnginePool::Lease>(std::move(lease));
[lease_ptr, prompt, max_tokens](...) mutable { ... }
```

The trade-off is explicit. `shared_ptr` adds one small heap allocation and reference count, but it makes the provider copyable while preserving exactly one underlying `Lease` object. When the final callback copy is destroyed, the `Lease` destructor returns the worker to the pool.

The same design pass removed `std::vector<bool>` from pool availability tracking. `vector<bool>` is a specialized bitset-like container whose `operator[]` returns a proxy object, not a normal `bool&`. Replacing it with `std::vector<std::uint8_t>` made the mutex-protected state easier to inspect and reason about.

#### Implementer phase: apply the smallest viable change

`02_implementer_notes.md` records the implementation details instead of hiding them behind a vague "fixed streaming" note:

- Added `#include <memory>` to `server/server.cpp`.
- Inserted `std::make_shared<EnginePool::Lease>(std::move(lease))` after the 503 pool-exhaustion branch.
- Replaced the lambda capture from move-only `lease` to copyable `lease_ptr`.
- Replaced `lease.engine()` calls with `lease_ptr->engine()`.
- Added `#include <cstdint>` to `server/engine_pool.h`.
- Changed `std::vector<bool>` to `std::vector<std::uint8_t>`.
- Confirmed existing `engine_pool.cpp` assignments still work with `0` and `1` semantics.

This is a good example of controlled implementation: the change is narrow, the ownership model is preserved, and the notes make it possible for a reviewer to distinguish intended differences from accidental edits.

#### Reviewer phase: approve the fix, keep the warnings

`03_reviewer_report.md` approved the change with no critical or major findings, but it did not rubber-stamp everything. It recorded three warnings:

1. The lambda remained marked `mutable` even though the captured values were not modified. This is harmless but misleading because it suggests mutation that does not exist.
2. cpp-httplib's `ContentProviderAdapter` copies the provider internally. The reviewer called this out to explain why copyability was not merely theoretical.
3. Some final `sink.write()` calls for timeout, done, and error events had previously ignored return values. That does not necessarily leak the worker because RAII still releases the lease, but it weakens diagnostics when the client disconnects near the end of a stream.

The review checklist also verified the subtle failure modes:

- The provider lambda is copy-constructible.
- The lease is released exactly once.
- Empty leases from the 503 branch do not release anything.
- `available()` is checked before moving the lease.
- `uint8_t` availability flags remain compatible with existing checkout/release logic.
- RAII release still works through exceptions, timeout, and disconnected clients.

#### Postmortem: how the system improved

The important improvement was not just the final code. It was the engineering loop:

- The architect found the abstraction boundary where move-only C++ ownership met copy-based callback storage.
- The implementer made a targeted patch instead of redesigning the server.
- The reviewer validated both normal execution and cleanup paths.
- Warnings were preserved for future cleanup rather than erased to make the report look cleaner.

That loop directly improves reliability in an inference server. A worker lease bug is not an ordinary local defect; under load, it can become a stuck worker, double release, pool corruption, or a 503 storm. By forcing ownership, callback copyability, timeout behavior, and disconnect behavior into written artifacts, the project evolved from "it streams tokens" toward "it streams tokens while maintaining pool invariants."

The same mindset applies to the Docker and Web UI evidence in this README. Failed commands, proxy issues, and shell quoting bugs are included because real deployment work includes those edges. The documentation now records both the desired path and the failure modes that were actually encountered.

### Engineering Story

This project started from a practical constraint: run an LLM under my own control, on commodity cloud infrastructure, without routing prompts through an external API. The target was not a demo script. It had to load a real GGUF model, survive container boundaries, expose HTTP access, and be diagnosable when the cloud network or container runtime disagreed with the plan.

The first class of problems came from infrastructure, not model code. On Oracle Linux, SELinux can block a container from reading a host-mounted model directory even when Unix file permissions appear correct. The operational fix is the Podman `:Z` mount suffix, which relabels the volume for the container. That detail matters because a model server with a perfect binary and an unreadable model is still down.

The second problem was the Podman vs Docker mismatch. The deployment target uses Podman-compatible semantics, but local verification used Docker Desktop. `docker run --replace` failed because Docker 29.4.1 does not accept that Podman-style flag. The fix was not to pretend the command worked; it was to document the divergence and use the Docker-compatible sequence `docker rm -f` followed by `docker run` with the same container name, port mapping, volume, image, and server arguments.

The third issue was an ENTRYPOINT/CMD boundary. A container image should pin the executable but leave runtime arguments overrideable. The correct pattern is an `ENTRYPOINT` for the server binary and `CMD` for default arguments. If those are collapsed incorrectly, users either cannot override model paths cleanly or accidentally replace the executable instead of the arguments.

The fourth issue was OCI networking. Listening inside the process is not the same as being reachable from outside. The server must bind to `0.0.0.0`, the container runtime must publish `0.0.0.0:8080:8080`, the host firewall must allow TCP 8080, and the OCI VCN security rules must allow ingress. A failure at any layer looks like "the server is down" unless the layers are checked separately.

The fifth issue was inside the C++ runtime: a move-only `EnginePool::Lease` collided with a copyable `std::function` callback boundary in cpp-httplib. That was solved through the multi-agent review loop described above: identify the ownership mismatch, apply a narrow `shared_ptr<Lease>` capture fix, remove `vector<bool>` proxy state, and verify the release paths.

### Why This Project Matters

Local LLM deployment matters because inference is no longer only an application concern. It is an infrastructure concern: data locality, network exposure, model artifact management, CPU/GPU economics, and operational reproducibility all affect whether the system is usable.

This repository ties those layers together. It shows the model format, runtime process, container packaging, cloud networking, API interaction, Web UI, screenshots, and failure history in one place. That makes it portfolio-worthy not because it is large, but because it demonstrates the kind of engineering that happens between "the model runs on my laptop" and "the service is reachable, observable, and explainable."

Reproducibility is the core value. The documentation does not only show the successful path; it records the exact failures that blocked execution and the commands or design changes that resolved them. That makes the project useful as a reference for future deployments and credible as evidence of real infrastructure work.

### What I Learned

- System design: the clean boundary is not just API vs implementation; it is process, container, model artifact, network, and client behavior.
- Container debugging: model volume access, entrypoint semantics, and Docker/Podman flag differences are first-order deployment risks.
- Infrastructure debugging: OCI access requires reasoning across the application listener, container port publishing, host firewall, and VCN ingress rules.
- C++ ownership: RAII works only when callback lifetimes and copy semantics are understood at library boundaries.
- Verification discipline: screenshots, curl outputs, and logs are stronger documentation when generated from real execution rather than rewritten by hand.
- Multi-agent workflow: separating architecture, implementation, and review made the system better because each step produced artifacts that could be audited later.
