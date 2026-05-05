# ── Stage 1: build ───────────────────────────────────────────────────────────
FROM ubuntu:22.04 AS builder

ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        cmake \
        git \
        ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY . .

RUN cmake -B build \
        -DCMAKE_BUILD_TYPE=Release \
        -DGGML_NATIVE=OFF \
        -DLLAMA_NATIVE=OFF \
    && cmake --build build --target llm-runtime -j$(nproc)

# ── Stage 2: runtime ─────────────────────────────────────────────────────────
FROM ubuntu:22.04 AS runtime

ARG DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        libgomp1 \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /app
COPY --from=builder /src/build/llm-runtime .

COPY --from=builder /src/build/bin/libllama.so* /usr/local/lib/
COPY --from=builder /src/build/bin/libggml*.so* /usr/local/lib/

RUN ldconfig

VOLUME ["/models"]
EXPOSE 8080

ENTRYPOINT ["./llm-runtime"]
CMD ["--serve", "8080", "/models/model.gguf", "--workers", "2"]
