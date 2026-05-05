# Architect Design: Fix Missing libllama.so in Docker Runtime

## 문제 분석

런타임 컨테이너에서 `./llm-runtime` 실행 시 다음 에러로 즉시 실패:

```
./llm-runtime: error while loading shared libraries:
libllama.so.0: cannot open shared object file: No such file or directory
```

빌드 스테이지에서는 모든 공유 라이브러리가 정상적으로 빌드되지만, 런타임 스테이지로는 실행 파일(`/src/build/llm-runtime`)만 복사되고 의존 공유 라이브러리들은 복사되지 않음.

### 의존성 체인
- `llm-runtime` 실행 파일 → `libllama.so.0` (직접 의존)
- `libllama.so.0` → `libggml.so`, `libggml-base.so`, `libggml-cpu.so` (전이 의존)
- 모든 의존 라이브러리는 빌드 시 `/src/build/bin/` 에 생성됨

## 근본 원인

1. 현재 Dockerfile의 `COPY --from=builder /src/build/llm-runtime .` 라인은 **executable만** 복사한다.
2. llama.cpp는 `BUILD_SHARED_LIBS=ON` 기본값으로 빌드되어 동적 링크된 `.so` 파일들을 생성한다.
3. 런타임 스테이지에는 llama.cpp 관련 공유 라이브러리가 전혀 존재하지 않으므로 동적 로더(ld.so)가 `libllama.so.0`를 찾을 수 없다.
4. CMake 빌드 출력 위치:
   - 실행 파일: `/src/build/llm-runtime`
   - 공유 라이브러리: `/src/build/bin/lib{llama,ggml,ggml-base,ggml-cpu}.so*` (버전 심볼릭 링크 포함)

## 수정 설계

### Dockerfile 변경사항 (diff)

```diff
 # ── Stage 2: runtime ─────────────────────────────────────────────────────────
 FROM ubuntu:22.04 AS runtime

 ARG DEBIAN_FRONTEND=noninteractive
 RUN apt-get update && apt-get install -y --no-install-recommends \
         libgomp1 \
     && rm -rf /var/lib/apt/lists/*

 WORKDIR /app
 COPY --from=builder /src/build/llm-runtime .
+
+# Copy llama.cpp shared libraries (libllama.so*, libggml*.so*) including
+# version symlinks (e.g. libllama.so -> libllama.so.0) into the standard
+# system library path so the dynamic linker can resolve them automatically.
+COPY --from=builder /src/build/bin/libllama.so* /usr/local/lib/
+COPY --from=builder /src/build/bin/libggml*.so* /usr/local/lib/
+
+# Refresh the dynamic linker cache so /usr/local/lib/ entries are indexed.
+RUN ldconfig

 VOLUME ["/models"]
 EXPOSE 8080

 ENTRYPOINT ["./llm-runtime"]
 CMD ["--serve", "8080", "/models/model.gguf", "--workers", "2"]
```

### 라이브러리 경로 분석

#### `/usr/local/lib/` 선택 이유 (vs `/app/`)

| 항목 | `/usr/local/lib/` (선택) | `/app/` (대안) |
|------|--------------------------|----------------|
| 표준 라이브러리 검색 경로 | 포함됨 (Debian/Ubuntu `/etc/ld.so.conf.d/libc.conf`) | 포함 안 됨 |
| 추가 환경 변수 필요 | 불필요 | `LD_LIBRARY_PATH=/app` 또는 RPATH 설정 필요 |
| `ldconfig` 효과 | 즉시 캐시 등록 | `ldconfig` 무효 (별도 설정 필요) |
| FHS 준수 | 준수 (`/usr/local/lib`는 로컬 설치 라이브러리 표준 위치) | 비표준 |
| 이미지 크기 영향 | 동일 | 동일 |

→ `/usr/local/lib/`이 **추가 설정 없이 동작하고 표준에 부합**하므로 채택.

#### `ldconfig` 필요성

- Ubuntu 22.04는 `/usr/local/lib`를 기본 검색 경로에 포함하지만, 동적 로더는 `/etc/ld.so.cache`를 통해 라이브러리를 빠르게 조회한다.
- COPY 직후에는 캐시에 새 라이브러리가 등록되지 않은 상태이므로 `ldconfig`로 캐시를 재생성해야 한다.
- 추가 효과: `libllama.so` (실제 파일) → `libllama.so.0` (심볼릭 링크 또는 SONAME) 매핑이 캐시에 등록되어 SONAME 기반 로딩이 보장된다.
- 만약 빌드 산출물이 SONAME만 있고 unversioned 심볼릭 링크가 없다면, `ldconfig`가 자동으로 SONAME 기반 링크를 생성해준다.

#### 와일드카드 패턴 사용 이유

llama.cpp의 공유 라이브러리는 일반적으로 다음 3종 파일 세트로 생성된다 (Linux ELF SONAME 규약):

```
libllama.so          → libllama.so.0   (개발용 unversioned 심볼릭 링크)
libllama.so.0        → libllama.so.0.x (SONAME 심볼릭 링크, 실제 ELF 의존성)
libllama.so.0.x      (실제 파일, 또는 버전이 단일 .so.N 형태)
```

- `libllama.so*` 와일드카드는 **실제 파일과 모든 버전 심볼릭 링크를 한꺼번에 복사**한다.
- 실행 파일은 SONAME(`libllama.so.0`)으로 의존하므로 심볼릭 링크가 누락되면 로딩 실패한다.
- `libggml*.so*` 패턴은 `libggml.so`, `libggml-base.so`, `libggml-cpu.so` 및 각각의 버전 링크 모두 매칭한다.
  - GPU 백엔드 활성화 시 추가될 수 있는 `libggml-cuda.so`, `libggml-vulkan.so` 등도 자동 포함.
- Docker COPY는 와일드카드를 지원하며 (BuildKit 포함), 매칭되는 파일이 0개일 경우에만 실패한다 (현재 빌드 설정에서는 항상 생성됨).

### 검증 방법

#### 1. 빌드 단계에서 라이브러리 산출물 확인

```bash
docker build --target builder -t llm-runtime:builder .
docker run --rm llm-runtime:builder ls -la /src/build/bin/
# 기대 출력: libllama.so, libllama.so.0, libggml.so, libggml-base.so, libggml-cpu.so 등
```

#### 2. 런타임 이미지에서 라이브러리 배치 및 캐시 검증

```bash
docker build -t llm-runtime:latest .
docker run --rm --entrypoint /bin/bash llm-runtime:latest -c "ls -la /usr/local/lib/"
docker run --rm --entrypoint /bin/bash llm-runtime:latest -c "ldconfig -p | grep -E 'llama|ggml'"
# 기대 출력: libllama.so.0 (libc6,x86-64) => /usr/local/lib/libllama.so.0  등
```

#### 3. `ldd`로 실행 파일의 의존성 해결 확인

```bash
docker run --rm --entrypoint /bin/bash llm-runtime:latest -c "ldd /app/llm-runtime"
# 기대 출력: 모든 의존성이 "=> /usr/local/lib/lib*.so" 형식으로 해결됨
# 실패 신호: "not found" 문자열이 출력되면 누락된 라이브러리 존재
```

#### 4. 실제 실행 테스트 (--help 등 가벼운 옵션)

```bash
docker run --rm llm-runtime:latest --help
# 기대: shared libraries 에러 없이 도움말 출력 또는 정상 시작
```

## 구현 지시사항 (implementer용)

### 수정 대상 파일
- `C:/vscode/llm-runtime/Dockerfile` (단일 파일)

### 정확한 변경 위치

**현재 30번 라인** 직후 (`COPY --from=builder /src/build/llm-runtime .` 다음, `VOLUME ["/models"]` 이전)에 다음 5줄을 삽입:

```dockerfile

# Copy llama.cpp shared libraries (libllama.so*, libggml*.so*) including
# version symlinks into the standard system library path.
COPY --from=builder /src/build/bin/libllama.so* /usr/local/lib/
COPY --from=builder /src/build/bin/libggml*.so* /usr/local/lib/

# Refresh the dynamic linker cache so /usr/local/lib/ entries are indexed.
RUN ldconfig
```

### 변경 후 최종 Dockerfile 구조 (런타임 스테이지)

```dockerfile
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
```

### 주의사항

1. **빌드 스테이지(builder)는 변경하지 않는다.** 빌드 산출물 위치(`/src/build/bin/`)는 CMake 설정에 의해 자동 결정되므로 그대로 유지.
2. **두 개의 COPY 지시문을 분리**한 이유: Docker COPY 와일드카드는 단일 패턴 매칭이 효율적이며, `libllama.so*`와 `libggml*.so*`는 다른 prefix이므로 패턴을 합치면 의도가 모호해진다. 가독성과 디버깅 편의를 위해 분리.
3. **`ldconfig`는 RUN 단계로 별도 실행**해야 하며 COPY와 합칠 수 없다 (Dockerfile 문법상).
4. **`libgomp1` 패키지는 유지**한다. llama.cpp의 OpenMP 의존성을 충족하는 핵심 런타임 라이브러리이며 제거 시 새로운 로딩 에러 발생.
5. 변경 후 `docker build --no-cache -t llm-runtime:latest .` 로 캐시 없이 재빌드하여 검증.

## 확인 필요 항목

- [ ] **확인 필요:** llama.cpp 빌드 시 `libggml-cpu.so` 외에 백엔드 가속 라이브러리(CUDA/Metal/Vulkan)가 활성화되는 경우, `libggml*.so*` 패턴이 모두 커버하는지 빌드 로그로 재확인 필요. 현재 Dockerfile은 CPU 전용이므로 문제없음.
- [ ] **확인 필요:** CMake에서 `BUILD_SHARED_LIBS=OFF`로 정적 빌드 전환 옵션이 향후 도입될 경우, 본 설계는 무효화됨. 현 시점 정적 링크 금지 제약에 따라 동적 링크 설계로 진행.
- [ ] **선택 사항:** 런타임 추적성을 위해 `ldconfig -p | grep llama`를 빌드 검증 단계 RUN으로 추가하는 것을 고려할 수 있으나, 이미지 빌드 출력에만 의미 있고 런타임에는 불필요하므로 본 설계에서는 제외.
