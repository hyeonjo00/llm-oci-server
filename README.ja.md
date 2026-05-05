# llama.cpp ローカル LLM サーバー

[English](README.md) | [한국어](README.ko.md) | [日本語](README.ja.md)

このプロジェクトは、llama.cpp、GGUF モデル、Docker 互換コンテナ、OCI 型のネットワーク公開を使ったセルフホスト LLM サーバーを文書化し、実行証拠で検証するものです。また、architect -> implementer -> reviewer ループで構築されたカスタム C++ ランタイムの開発履歴も保持しています。

## 1. Overview

このシステムは GGUF ファイルからローカル言語モデルを実行し、HTTP 経由で公開します。現在の実行証拠は、次の URL で到達可能な llama.cpp `llama-server` インスタンスから取得したものです。

```text
http://140.245.67.57:8080/#/
```

検証済みサーバーは以下を提供します。

- ブラウザから利用できる Web UI。
- llama-server フロントエンドを返す root HTTP endpoint。
- 推論用の `/completion` API endpoint。
- `/models/model.gguf` としてモデルをマウントする Docker 互換デプロイ。

このリポジトリには `llm-runtime/` 以下にカスタム C++ ランタイムも含まれています。そこでは SSE `/generate` endpoint、`EnginePool`、RAII lease 管理、llama.cpp bridge が実装されています。`llm-runtime/_workspace_prev11/` の開発ログは、下記の engineering workflow セクションの ground truth として扱います。

## 2. Language Versions

英語版 README が source of truth です。韓国語版と日本語版 README は同じ構造を保ち、同じ技術的詳細を保持します。

- [English](README.md)
- [한국어](README.ko.md)
- [日本語](README.ja.md)

## 3. System Architecture

実行されたサーバーパスは upstream llama.cpp の `llama-server` です。マウントされた GGUF モデルを読み込み、`0.0.0.0:8080` に bind し、Web UI を配信し、JSON 推論リクエストを受け付けます。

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

`llm-runtime/` のカスタムランタイムは、より明確な内部レイヤーを持ちます。

```text
main.cpp
  -> server/server.cpp          HTTP + SSE streaming
  -> server/engine_pool.cpp     worker checkout and RAII Lease
  -> core/inference_engine.cpp  C++ facade and PIMPL
  -> bindings/llama_wrapper.cpp llama.cpp C ABI bridge
```

## 4. Container and Deployment Model

デプロイモデルでは、ランタイム image と model artifact を分離します。

```text
Host / OCI VM
  ~/models/model.gguf
  Docker or Podman
    llama-server-run
      /app/llama-server
      /models/model.gguf
      0.0.0.0:8080
```

モデルは image にコピーせず mount します。この選択により image は小さくなり、rebuild なしでモデルを交換でき、巨大な model artifact を provisioned storage に置く OCI 型の運用にも合います。

公開アクセスには 3 つのレイヤーが必要です。

| Layer | Requirement |
|---|---|
| Server process | `--host 0.0.0.0 --port 8080` |
| Container runtime | `-p 0.0.0.0:8080:8080` |
| OCI network | TCP 8080 allowed by host firewall and VCN security rules |

## 5. Real Execution Evidence

このリポジトリには mock ではなく、実行から生成した証拠が含まれています。

| Evidence | File |
|---|---|
| Server startup logs | `docs/screenshots/server_running.txt` |
| API request command | `docs/screenshots/api_request.txt` |
| API response | `docs/screenshots/api_response.txt` |
| Server screenshot rendering | `docs/screenshots/server_running.png` |
| API request screenshot rendering | `docs/screenshots/api_request.png` |
| API response screenshot rendering | `docs/screenshots/api_response.png` |
| Live Web UI screenshot | `docs/screenshots/web_ui.png` |

サーバーログ証拠には以下が含まれます。

```text
main: model loaded
main: server is listening on http://0.0.0.0:8080
```

prompt `Hello` から得られた実際の `/completion` 応答には以下が含まれていました。

```text
, world! How can I modify the code to calculate the distance between a point and a circle?
```

## 6. API Usage

llama.cpp server は `/completion` を公開します。

```bash
curl http://127.0.0.1:8080/completion \
  -H "Content-Type: application/json" \
  -d '{
    "prompt": "Hello",
    "n_predict": 30
  }'
```

応答は JSON で、生成された `content`、token count、model name、stop reason、timing data を含みます。

検証済み応答の値は以下です。

| Metric | Value |
|---|---:|
| Prompt tokens | 2 |
| Predicted tokens | 21 |
| Prompt throughput | 49.88 tokens/sec |
| Prediction throughput | 33.12 tokens/sec |

## Web Interface

システムはブラウザでアクセス可能な UI も提供します。

```text
http://140.245.67.57:8080/#/
```

ユーザーはページを開き、message composer に prompt を入力し、必要に応じて file upload を行い、読み込まれた `model.gguf` を選択して、同じ llama-server process 経由でリクエストを送信できます。

### UI Overview

![Web UI](docs/screenshots/web_ui.png)

### Example Interaction

![Interaction](docs/screenshots/web_ui_interaction.png)

## 8. Screenshots

![Server Running](docs/screenshots/server_running.png)

![API Request](docs/screenshots/api_request.png)

![API Response](docs/screenshots/api_response.png)

## 9. Technical Whitepapers

詳細な whitepaper は以下にあります。

- [English whitepaper](docs/whitepaper_en.md)
- [Korean whitepaper](docs/whitepaper_ko.md)

そこには architecture diagram、execution flow、containerization strategy、inference pipeline、networking、failure analysis、performance notes、trade-offs が含まれます。

## 10. Failure Cases and Debugging Notes

検証中に発生した実際の failure は、運用上の edge case を説明するため保持しています。

| Failure | Cause | Resolution |
|---|---|---|
| Docker API unavailable | Docker Desktop engine was not running | Started Docker Desktop headlessly enough for Docker API access |
| Docker API permission denied | Windows named-pipe access required elevation | Reran Docker commands with elevated execution |
| `llama-server:latest` missing | Image was not present locally | Built a real `llama-server` image from checked-in llama.cpp source |
| `docker run --replace` failed | Docker 29.4.1 does not accept Podman-style `--replace` | Used Docker-compatible `docker rm -f` followed by `docker run` |
| PowerShell JSON quoting broke curl body | Inline JSON lost quotes | Used a properly escaped `cmd.exe` curl command |
| Browser screenshot proxy failure risk | Environment proxy pointed to `127.0.0.1:9` | Cleared proxy variables and used headless Chrome with `--no-proxy-server` |

これは見た目だけの問題ではありません。再現可能な deployment path と、特定の shell と machine でしか動かない README の差になります。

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

このプロジェクトは一回限りの code dump として作られたものではありません。`llm-runtime/_workspace_prev11/` の開発ログは、move-only の inference worker lease を保持しながら SSE response を安全に stream するという具体的な defect に対して、architect -> implementer -> reviewer ループが使われたことを示しています。

#### Architect phase: ownership mismatch の特定

`01_architect_design.md` は中心的な設計 failure を特定しています。`cpp-httplib::set_chunked_content_provider` は content provider を `std::function` として保持します。`std::function` は copy-constructible な callable を要求します。元の方向性では `EnginePool::Lease` を直接 capture していました。

```cpp
[lease = std::move(lease), prompt, max_tokens](...) mutable { ... }
```

lease は move-only RAII object なので、この設計は自然に見えます。しかし callback boundary では誤りでした。cpp-httplib 内部の callback wrapper は callable を copy する可能性があります。move-only capture は compile failure になるか、危険な lifetime workaround を誘発します。

Architect は lease を一度だけ `std::shared_ptr<EnginePool::Lease>` に move し、その shared pointer を capture する方針を選びました。

```cpp
auto lease_ptr = std::make_shared<EnginePool::Lease>(std::move(lease));
[lease_ptr, prompt, max_tokens](...) mutable { ... }
```

trade-off は明確です。`shared_ptr` は小さな heap allocation と reference count を追加しますが、provider を copyable にしつつ、実体としての `Lease` object を 1 つだけ保ちます。最後の callback copy が破棄されると `Lease` destructor が worker を pool に返します。

同じ設計段階で、pool availability tracking から `std::vector<bool>` も削除されました。`vector<bool>` は特殊化された bitset 風 container で、`operator[]` は通常の `bool&` ではなく proxy object を返します。`std::vector<std::uint8_t>` への置換により、mutex で保護された状態が inspect しやすく、推論しやすくなりました。

#### Implementer phase: 最小限で有効な変更

`02_implementer_notes.md` は実装内容を曖昧な "fixed streaming" ではなく具体的に記録しています。

- `server/server.cpp` に `#include <memory>` を追加。
- 503 pool-exhaustion branch の後に `std::make_shared<EnginePool::Lease>(std::move(lease))` を挿入。
- lambda capture を move-only `lease` から copyable `lease_ptr` に変更。
- `lease.engine()` を `lease_ptr->engine()` に変更。
- `server/engine_pool.h` に `#include <cstdint>` を追加。
- `std::vector<bool>` を `std::vector<std::uint8_t>` に変更。
- 既存の `engine_pool.cpp` の代入が `0` / `1` semantics で引き続き動作することを確認。

これは制御された実装の良い例です。変更範囲は狭く、ownership model は保たれ、reviewer が意図された差分と偶発的な編集を区別できる notes が残っています。

#### Reviewer phase: fix を承認し、warning を残す

`03_reviewer_report.md` は critical/major finding なしで変更を承認しましたが、無条件に rubber stamp したわけではありません。3 つの warning を残しています。

1. lambda に `mutable` が残っているが、captured values は変更されていない。害は小さいが、存在しない mutation を示唆するため misleading。
2. cpp-httplib の `ContentProviderAdapter` は provider を内部で copy する。copyability が理論上の問題ではないことを説明するため記録。
3. timeout、done、error event の最終 `sink.write()` で return value を無視していた箇所がある。RAII が lease を解放するため必ず leak するわけではないが、stream 終了直前の client disconnect 診断が弱くなる。

review checklist は微妙な failure mode も検証しました。

- provider lambda は copy-constructible。
- lease は正確に 1 回 release される。
- 503 branch の empty lease は何も release しない。
- `std::move` の前に `available()` が確認される。
- `uint8_t` availability flag は既存の checkout/release logic と互換。
- exception、timeout、client disconnect でも RAII release が機能する。

#### Postmortem: system がどう改善したか

重要な改善は最終コードだけではありません。engineering loop そのものです。

- Architect は move-only C++ ownership と copy-based callback storage が衝突する abstraction boundary を見つけた。
- Implementer は server 全体を redesign せず、targeted patch を適用した。
- Reviewer は normal execution と cleanup path の両方を検証した。
- Warning は report をきれいに見せるために消されず、future cleanup のため保存された。

このループは inference server の reliability を直接改善します。worker lease bug は単なる局所 bug ではありません。負荷下では stuck worker、double release、pool corruption、503 storm になり得ます。ownership、callback copyability、timeout behavior、disconnect behavior を文書化された artifact に強制的に落とすことで、プロジェクトは「token を stream する」段階から「pool invariant を保ちながら token を stream する」段階へ進化しました。

この README の Docker と Web UI の evidence にも同じ考え方を適用しています。failed command、proxy issue、shell quoting bug を含めているのは、実際の deployment work にはそのような edge が含まれるからです。documentation は望ましい path と、実際に遭遇した failure mode の両方を記録しています。

### Engineering Story

このプロジェクトは実用的な制約から始まりました。外部 API に prompt を送らず、commodity cloud infrastructure 上で、自分が制御する LLM を実行することが目的でした。目標は demo script ではありません。実際の GGUF model を読み込み、container boundary を越え、HTTP access を提供し、cloud network や container runtime が計画通りに動かないときに診断できる必要がありました。

最初の問題は model code ではなく infrastructure でした。Oracle Linux では Unix file permission が正しく見えても、SELinux が container から host-mounted model directory へのアクセスをブロックすることがあります。運用上の fix は Podman の `:Z` mount suffix です。これは volume を container に合わせて relabel します。binary が完全でも model を読めなければ model server は down なので、この detail は重要です。

二つ目の問題は Podman vs Docker mismatch でした。deployment target は Podman-compatible semantics を使いますが、local verification は Docker Desktop で行われました。`docker run --replace` は Docker 29.4.1 で失敗しました。Docker がその Podman-style flag を受け付けないためです。解決策は command が成功したふりをすることではなく、divergence を文書化し、同じ container name、port mapping、volume、image、server arguments を保ったまま Docker-compatible sequence である `docker rm -f` 後の `docker run` を使うことでした。

三つ目の問題は ENTRYPOINT/CMD boundary でした。container image は executable を固定しつつ runtime arguments を override 可能にすべきです。正しい pattern は server binary を `ENTRYPOINT` に置き、default arguments を `CMD` に置くことです。これを誤ると、model path をきれいに override できないか、arguments ではなく executable 自体を誤って置き換えることになります。

四つ目の問題は OCI networking でした。process 内で listen していることと外部から reachable であることは別です。server は `0.0.0.0` に bind し、container runtime は `0.0.0.0:8080:8080` を publish し、host firewall と OCI VCN security rules は TCP 8080 ingress を許可する必要があります。どの layer で失敗しても "server is down" に見えるため、layer ごとに切り分ける必要があります。

五つ目の問題は C++ runtime 内部にありました。move-only の `EnginePool::Lease` が cpp-httplib の copyable な `std::function` callback boundary と衝突しました。これは上で説明した multi-agent review loop によって解決されました。ownership mismatch を特定し、narrow な `shared_ptr<Lease>` capture fix を適用し、`vector<bool>` proxy state を除去し、release paths を検証しました。

### Why This Project Matters

local LLM deployment が重要なのは、inference がもはや application concern だけではないからです。data locality、network exposure、model artifact management、CPU/GPU economics、operational reproducibility がすべて system が実際に usable かどうかを左右します。

このリポジトリはそれらの layer を結びます。model format、runtime process、container packaging、cloud networking、API interaction、Web UI、screenshots、failure history を一か所で示します。この project が portfolio-worthy なのは規模が大きいからではなく、"model runs on my laptop" と "service is reachable, observable, and explainable" の間で発生する engineering を示しているからです。

中心的な価値は reproducibility です。documentation は successful path だけを示しません。実行を妨げた正確な failure と、それを解決した command や design change を記録します。そのため、この project は future deployment の reference であり、実際の infrastructure work の credible evidence でもあります。

### What I Learned

- System design: clean boundary は API vs implementation だけでなく、process、container、model artifact、network、client behavior を含む。
- Container debugging: model volume access、entrypoint semantics、Docker/Podman flag differences は first-order deployment risk。
- Infrastructure debugging: OCI access は application listener、container port publishing、host firewall、VCN ingress rules をまとめて推論する必要がある。
- C++ ownership: RAII は callback lifetime と copy semantics を library boundary で理解している場合にのみ正しく機能する。
- Verification discipline: screenshots、curl outputs、logs は hand-written summary ではなく real execution から生成されたときに documentation として強い。
- Multi-agent workflow: architecture、implementation、review を分離すると、各段階が後で audit 可能な artifact を残すため、system quality が上がる。
