# 설계 문서: Docker 컨테이너화

## 요구사항 분석

- 신규 파일만 생성 (Dockerfile, .dockerignore)
- 기존 C++ 소스 및 CMakeLists.txt 무변경
- multi-stage build 필수: builder(ubuntu:22.04) → runtime(ubuntu:22.04 minimal)
- 모델 파일은 volume mount, 이미지에 포함 금지
- 포트 8080 노출
- 기본 실행: `./llm-runtime --serve 8080 /models/model.gguf --workers 2`

## 프로젝트 빌드 분석

**소스 구조:**
```
CMakeLists.txt          ← project(llm-runtime) → binary: llm-runtime
main.cpp
core/inference_engine.{h,cpp}
bindings/llama_wrapper.cpp
server/{engine_pool,server}.{h,cpp}
llama.cpp/              ← git submodule (로컬 체크아웃 존재)
```

**외부 의존성:**
- llama.cpp: `add_subdirectory("${LLAMA_CPP_DIR}")` → static lib 빌드
- httplib v0.18.3: FetchContent (빌드 시 git clone 필요)
- nlohmann_json v3.11.3: FetchContent (빌드 시 git clone 필요)

**CMake 빌드 플래그:**
- `-DCMAKE_BUILD_TYPE=Release`
- `-DGGML_NATIVE=OFF` ← 다른 CPU에서도 동작하도록 host-specific 최적화 비활성화

**바이너리 위치:** `build/llm-runtime`

## Dockerfile 설계

### Stage 1: builder

```
FROM ubuntu:22.04 AS builder
```

설치 패키지:
- `build-essential` (gcc, g++, make, libc-dev)
- `cmake`
- `git` (FetchContent가 git clone 필요, llama.cpp submodule 메타데이터 불필요)
- `ca-certificates` (HTTPS FetchContent 다운로드)

빌드 순서:
1. `COPY . .` (build context 전체)
2. `cmake -B build -DCMAKE_BUILD_TYPE=Release -DGGML_NATIVE=OFF`
3. `cmake --build build --target llm-runtime -j$(nproc)`

### Stage 2: runtime

```
FROM ubuntu:22.04 AS runtime
```

설치 패키지:
- `libgomp1` ← llama.cpp OpenMP 런타임 (없으면 실행 시 libgomp.so.1 오류)
- libstdc++6, libc6 ← ubuntu:22.04 base에 이미 포함

복사:
- `COPY --from=builder /src/build/llm-runtime /app/llm-runtime`

설정:
- `WORKDIR /app`
- `VOLUME ["/models"]`
- `EXPOSE 8080`
- `ENTRYPOINT ["./llm-runtime"]`
- `CMD ["--serve", "8080", "/models/model.gguf", "--workers", "2"]`

ENTRYPOINT + CMD 분리 이유:
- 사용자가 CMD만 오버라이드하여 workers 수 변경 가능
- `docker run -i llm-server /models/model.gguf` 로 CLI 모드 사용 가능

## .dockerignore 설계

제외 대상:
- `**/.git/` ← 루트 .git + llama.cpp/.git 모두 제외 (소스 불필요, 크기 절약)
- `build/` ← 기존 빌드 아티팩트 (컨테이너 내에서 재빌드)
- `_workspace*/` ← 파이프라인 워크스페이스 파일
- `models/` ← 모델 파일 (volume mount 대상)
- `*.gguf` ← 안전망: 루트에 있는 gguf 파일도 제외
- `*.log` ← 로그 파일

포함 필수:
- `llama.cpp/` 소스 (단, `.git/` 제외)
- `CMakeLists.txt`, `main.cpp`, `core/`, `bindings/`, `server/`

## 확인 필요 항목

1. **llama.cpp 버전 태그**: packed-refs에서 `b8994` 확인됨. FetchContent는 인터넷 없이도 llama.cpp submodule이 로컬에 있으면 동작.

2. **libgomp 의존 여부**: llama.cpp는 CPU 경로에서 OpenMP 사용. `-DGGML_OPENMP=OFF`로 비활성화 가능하나, 성능 저하가 있으므로 libgomp1 설치를 권장.

3. **static vs shared linking**: llama.cpp 기본 빌드는 static. `ldd` 결과상 libgomp.so.1, libstdc++.so.6, libc.so.6 외 추가 so가 없을 가능성 높음.
