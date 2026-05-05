# Reviewer Report: Fix Missing libllama.so in Docker Runtime

## 최종 결론
**승인** — 설계 문서와 구현이 일치하며, 누락된 공유 라이브러리 문제를 정확히 해결한다. CRITICAL 이슈 없음. WARN 1건, INFO 2건은 implementer 판단에 맡긴다.

## 이슈 목록

### CRITICAL
없음.

### WARN
- **W1. `libggml*.so*` 와일드카드의 GPU 백엔드 비활성 시 매칭 실패 가능성**
  현재 Dockerfile은 CPU 전용 빌드(`GGML_NATIVE=OFF`, GPU 옵션 없음)이므로 `libggml.so*`, `libggml-base.so*`, `libggml-cpu.so*`가 모두 생성되어 매칭 보장된다. 다만 향후 빌드 옵션이 변경되어 ggml 출력이 단일 정적 통합으로 바뀌거나 prefix 규약이 바뀌면 wildcard가 0개를 매칭해 `COPY` 자체가 실패할 수 있다. 현 시점에는 문제없으나, 빌드 옵션 변경 시 본 라인을 함께 검토해야 한다.

### INFO
- **I1. ldd 검증 단계 미포함**
  설계서의 검증 절차(ldd 결과에 "not found" 미존재 확인)는 빌드 산출물 자체에는 포함되지 않는다. CI에서 `RUN ldd /app/llm-runtime | grep -v 'not found'` 스타일의 자체 검사를 추가하면 회귀를 빌드 시점에 잡을 수 있다. 필수는 아님.
- **I2. 라이브러리 COPY 후 ldconfig 사이의 캐시 효율**
  두 개의 COPY 지시문은 가독성을 위해 분리되었으나 Docker 레이어가 분리되어 캐시 무효화 단위가 늘어난다. 현재 변경 빈도가 낮은 단계라 영향 미미.

## 상세 분석

### 정확성 (Correctness)
1. **라이브러리 소스 경로 일치성**: `llama.cpp/CMakeLists.txt:20-21`에서 `CMAKE_RUNTIME_OUTPUT_DIRECTORY`와 `CMAKE_LIBRARY_OUTPUT_DIRECTORY`가 모두 `${CMAKE_BINARY_DIR}/bin`으로 설정된다. llm-runtime 빌드 디렉토리는 `/src/build`이므로 라이브러리는 `/src/build/bin/`에 생성된다. Dockerfile의 `COPY --from=builder /src/build/bin/libllama.so*`, `/src/build/bin/libggml*.so*` 경로가 정확히 일치한다. **OK**

2. **와일드카드 패턴의 포괄성**: Linux ELF SONAME 규약상 `libllama.so`, `libllama.so.0`, `libllama.so.0.x` 등 모든 변형이 `libllama.so*` 패턴에 매칭된다. `libggml*.so*`는 `libggml.so`, `libggml-base.so`, `libggml-cpu.so` 및 각각의 SONAME 링크를 모두 커버한다. **OK**

3. **ldconfig 실행 순서**: 두 COPY 지시문 직후 별도 `RUN ldconfig`가 위치하여 `/usr/local/lib/`에 새 라이브러리가 배치된 뒤 캐시가 갱신된다. 순서 정확. **OK**

4. **dynamic linker search path 포함 여부**: Ubuntu 22.04는 `/etc/ld.so.conf.d/libc.conf`에 `/usr/local/lib`가 기본 포함되며, `ldconfig` 실행 시 즉시 캐시에 인덱싱된다. 추가 `LD_LIBRARY_PATH` 설정 불필요. **OK**

5. **빌드 스테이지 변경 없음**: builder 스테이지는 그대로 유지되어 빌드 산출물 위치와 빌드 옵션에 영향 없음. 설계 지시 준수. **OK**

### 잠재적 문제 (Edge Cases)
6. **와일드카드 0매칭 빌드 실패**: 현재 빌드 옵션(CPU only, `BUILD_SHARED_LIBS` 기본 ON)에서는 `libllama.so*`와 `libggml*.so*` 둘 다 항상 1개 이상 매칭됨이 보장된다. 위험 → WARN(W1)에 기재.

7. **`--target llm-runtime`의 의존 라이브러리 자동 빌드**: CMake의 `target_link_libraries(llm-runtime PRIVATE llama ...)` 의존성이 선언되어 있어 `--target llm-runtime`만 빌드해도 transitive dependency인 `llama`, `ggml`, `ggml-base`, `ggml-cpu` 공유 라이브러리가 자동으로 빌드된다. **OK**

8. **SONAME 심볼릭 링크 처리**: 와일드카드 `*`가 unversioned (`libllama.so`), versioned (`libllama.so.0`), full version (`libllama.so.0.x`) 모든 변형을 매칭한다. 또한 만에 하나 unversioned 링크가 누락되더라도 `ldconfig`가 SONAME 기반 자동 링크를 생성한다 (이중 안전망). **OK**

### 이미지 최소화
9. **불필요한 파일 포함 여부**: runtime 이미지는 `llm-runtime` 실행 파일과 필요한 `.so` 파일만 복사한다. 빌드 도구나 소스 코드는 builder 스테이지에 격리되어 있다. **OK**

10. **`libgomp1` 유지 여부**: llama.cpp는 OpenMP를 사용하므로 `libgomp1`은 필수 런타임 의존성이다. 유지 결정 정확. **OK**

### 보안
11. **builder 산출물의 runtime 격리**: `COPY --from=builder`로 명시적으로 필요한 파일(실행 파일 + `.so`)만 복사하므로 빌드 도구, git, cmake, 소스코드, 빌드 임시 파일이 runtime 이미지에 노출되지 않는다. **OK**

## 설계-구현 일치 여부
- 설계 문서(`01_architect_design.md`) 라인 138-149의 "정확한 변경 위치"와 implementer가 적용한 라인 32-35가 완전히 일치.
- 빈 줄 포매팅(섹션 구분), 두 개 COPY 분리, `RUN ldconfig` 별도 실행 모두 설계 지시대로 적용됨.
- builder 스테이지 무변경 제약 준수.
- `libgomp1` 유지 제약 준수.

## 검증 권고
implementer/orchestrator는 다음 명령으로 최종 확인 권장:
```
docker build --no-cache -t llm-runtime:latest .
docker run --rm --entrypoint /bin/bash llm-runtime:latest -c "ldd /app/llm-runtime | grep -E 'llama|ggml'"
docker run --rm --entrypoint /bin/bash llm-runtime:latest -c "ldconfig -p | grep -E 'llama|ggml'"
```
모든 의존성이 `=> /usr/local/lib/...`로 해결되고 "not found"가 없으면 PASS.
