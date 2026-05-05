# 리뷰 보고서

## 결론: 승인

---

## CRITICAL

없음.

---

## WARN

### W1. `-DGGML_NATIVE=OFF` 플래그 이름 불확실
`CMakeLists.txt:9`에서 `llama.cpp` submodule을 `add_subdirectory`로 추가함. 구 버전(b4000 이전)은 `LLAMA_NATIVE`, 신 버전은 `GGML_NATIVE`를 사용.
`b8994`는 ggml 서브디렉토리를 포함하는 신 버전이므로 `GGML_NATIVE=OFF`가 맞으나, 잘못된 플래그는 CMake에서 경고 없이 무시되어 native 최적화가 그대로 켜질 수 있음.
**보강 방법:** `-DGGML_NATIVE=OFF -DLLAMA_NATIVE=OFF` 양쪽 모두 지정 (중복 무해함).

### W2. 컨테이너가 root 권한으로 실행
`USER` 지시어 없음. 바이너리 및 `/models` 마운트에 대해 root 접근이 가능한 상태.
로컬 프로덕션이라면 허용 가능하나, 외부 노출 시 보안 위험.

---

## INFO

### I1. HEALTHCHECK 미설정
`HEALTHCHECK --interval=30s CMD curl -sf http://localhost:8080/generate || exit 1` 추가 시 Docker Compose/Swarm 통합 용이.

### I2. `.dockerignore`에 `.claude/` 미제외
빌드 컨텍스트에 `.claude/` (에이전트 정의, 스킬 마크다운 파일)가 포함됨. 빌드에 영향은 없으나 컨텍스트 크기를 약간 증가시킴.

### I3. `*.gguf` 패턴 중복
`models/` 패턴이 `models/qwen2.5-0.5b-instruct-q4_k_m.gguf`를 커버함. `*.gguf`는 루트 직계 파일만 추가로 제외하는 안전망으로 무해함.

---

## 설계-구현 일치 여부

| 항목 | 설계 | 구현 | 일치 |
|------|------|------|------|
| base image | ubuntu:22.04 양쪽 | ubuntu:22.04 양쪽 | ✓ |
| multi-stage | builder + runtime | builder + runtime | ✓ |
| `-DGGML_NATIVE=OFF` | 필수 | 적용 | ✓ |
| `--target llm-runtime` | 권장 | 적용 | ✓ |
| `libgomp1` | 필수 | 설치 | ✓ |
| COPY 경로 | `/src/build/llm-runtime` | 일치 | ✓ |
| ENTRYPOINT + CMD 분리 | 설계대로 | 적용 | ✓ |
| VOLUME /models | 필수 | 적용 | ✓ |
| EXPOSE 8080 | 필수 | 적용 | ✓ |
| 모델 hardcode 금지 | CMD에서 /models/model.gguf | volume mount 전제 | ✓ |
