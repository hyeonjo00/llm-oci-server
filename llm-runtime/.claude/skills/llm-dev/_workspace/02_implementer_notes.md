# Implementer Notes

## 수정된 파일
- `Dockerfile`: runtime 스테이지에 `libllama.so*`, `libggml*.so*` 공유 라이브러리 복사 및 `ldconfig` 실행 단계 추가.

## 변경 diff
변경 전 (runtime 스테이지 일부):
```
WORKDIR /app
COPY --from=builder /src/build/llm-runtime .

VOLUME ["/models"]
```

변경 후 (runtime 스테이지 일부):
```
WORKDIR /app
COPY --from=builder /src/build/llm-runtime .

COPY --from=builder /src/build/bin/libllama.so* /usr/local/lib/
COPY --from=builder /src/build/bin/libggml*.so* /usr/local/lib/

RUN ldconfig

VOLUME ["/models"]
```

## 구현 결정사항
- 설계 문서 지시대로 `COPY --from=builder /src/build/llm-runtime .` 직후, `VOLUME ["/models"]` 직전에 삽입.
- builder 스테이지 및 `libgomp1` 설치 단계는 변경하지 않음.
- 빈 줄 포매팅(섹션 구분) 유지: COPY 블록과 RUN 블록, VOLUME 블록을 한 줄씩 띄움.
- 와일드카드 `libllama.so*` / `libggml*.so*`는 SONAME 심볼릭 링크와 실제 `.so` 파일을 모두 포함하도록 설계서 그대로 채택.

## 검증
- 수정 후 파일 재읽기로 라인 32~35 삽입 확인.
- 들여쓰기 없이 최상위 명령으로 작성됨 (Dockerfile 문법 적합).
- 기존 ENTRYPOINT/CMD/EXPOSE/VOLUME 순서 유지 확인.
- 컴파일/빌드 영향: builder 스테이지 미변경이므로 빌드 산출물 동일. runtime 이미지 크기는 공유 라이브러리만큼 증가 예상.
