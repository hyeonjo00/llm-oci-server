# Implementer Notes

## 생성 파일

- `Dockerfile`
- `.dockerignore`

## 결정 사항

### 1. `-DGGML_NATIVE=OFF` 선택
설계 문서대로 적용. builder 호스트 CPU(예: AVX-512)에서 빌드한 바이너리가 runtime 컨테이너(다른 CPU)에서 실행될 때 SIGILL 방지.

### 2. `--target llm-runtime` 지정
CMakeLists.txt에 `add_executable(llm-runtime ...)` 하나만 있으나, llama.cpp의 `add_subdirectory`가 수십 개의 예제 빌드를 유발할 수 있음. target 지정으로 불필요한 빌드 시간 제거.

### 3. `libgomp1`만 추가
ubuntu:22.04 base image에 libstdc++6, libc6 이미 포함. llama.cpp static link 전제 하에 OpenMP 런타임만 추가 필요.

### 4. `**/.git/` 패턴 선택
`.git/` 단독 패턴은 루트만 제외. `llama.cpp/.git/` (shallow clone metadata, ~수MB)도 제외하기 위해 `**/.git/` 사용. llama.cpp 소스 파일 자체는 포함됨.

### 5. ENTRYPOINT + CMD 분리
- ENTRYPOINT: `["./llm-runtime"]` 고정
- CMD: `["--serve", "8080", "/models/model.gguf", "--workers", "2"]` 오버라이드 가능
- 사용자가 `docker run llm-server --serve 8080 /models/custom.gguf --workers 4` 또는
  `docker run -i llm-server /models/model.gguf` (CLI 모드) 사용 가능

## 이슈

없음.
