---
name: llm-dev
description: >
  llm-runtime C++ 프로젝트의 기능 추가·수정·리팩토링 요청을 architect → implementer → reviewer 파이프라인으로 처리하는 개발 하네스 오케스트레이터.
  "기능 추가", "구현해줘", "수정해줘", "리팩토링", "inference_engine에 X 추가", "sampling 전략", "streaming", "temperature",
  "컨텍스트 크기", "max_new_tokens", "chat template", "batch" 등 이 프로젝트 코드 변경 요청 시 반드시 이 스킬을 사용하라.
  "다시 구현", "재실행", "이전 결과 수정", "리뷰 결과 반영" 등 후속 작업도 이 스킬로 처리한다.
  단순 코드 설명·질문은 직접 응답 가능.
---

## 실행 모드: 에이전트 팀 (파이프라인)

architect → implementer → reviewer 순서로 실행한다. 팀원들이 SendMessage로 직접 연락하며 진행 상황을 전달한다.

## Phase 0: 컨텍스트 확인

`_workspace/` 디렉토리 존재 여부를 확인한다.

- **없음** → 초기 실행: Phase 1부터 시작
- **있음 + 사용자가 부분 수정 요청** ("리뷰 반영해줘", "CRITICAL만 고쳐줘") → 부분 재실행: 해당 에이전트만 호출
- **있음 + 새 기능 요청** → 새 실행: 기존 `_workspace/`를 `_workspace_prev/`로 이동한 뒤 시작

## Phase 1: 팀 구성

```
TeamCreate("llm-dev-team", ["architect", "implementer", "reviewer"])
```

`_workspace/` 디렉토리를 생성한다 (없는 경우).

사용자 요청을 architect에게 전달한다:
- 기능 설명 (자연어)
- 변경 범위 힌트 (있으면)
- 이전 _workspace의 관련 파일 (후속 작업인 경우)

## Phase 2: 설계 (architect)

architect에게 TaskCreate:
```
작업: 설계 문서 작성
입력: 사용자 요청, 기존 소스 파일들
출력: _workspace/01_architect_design.md
완료 조건: implementer에게 SendMessage 전송
```

architect가 SendMessage로 "설계 완료" 알림을 보낼 때까지 대기한다.

## Phase 3: 구현 (implementer)

implementer에게 TaskCreate:
```
작업: 코드 구현
입력: _workspace/01_architect_design.md
출력: 수정된 소스 파일들, _workspace/02_implementer_notes.md
완료 조건: reviewer에게 SendMessage 전송
```

implementer가 SendMessage로 "구현 완료" 알림을 보낼 때까지 대기한다.

## Phase 4: 리뷰 (reviewer)

reviewer에게 TaskCreate:
```
작업: 코드 리뷰
입력: 수정된 소스 파일들, _workspace/01_architect_design.md, _workspace/02_implementer_notes.md
출력: _workspace/03_reviewer_report.md
완료 조건: orchestrator에게 SendMessage 전송
```

reviewer가 SendMessage로 결과를 보낼 때까지 대기한다.

## Phase 5: 결과 처리

reviewer의 결론에 따라 분기한다:

**승인인 경우:**
- 팀 정리: TeamDelete("llm-dev-team")
- 사용자에게 최종 보고: 수정된 파일 목록, WARN/INFO 요약

**수정 필요인 경우 (CRITICAL 존재):**
- implementer에게 재작업 지시 (reviewer의 CRITICAL 항목 전달)
- Phase 3~4 반복 (최대 2회)
- 2회 후에도 CRITICAL 해결 안 되면: 팀 정리 후 사용자에게 상황 보고 및 수동 개입 요청

## 에러 핸들링

| 상황 | 처리 |
|------|------|
| 에이전트 무응답 (5분 이상) | 해당 에이전트 재호출, 1회만 |
| 설계 문서 생성 실패 | architect 재호출 후 실패 시 사용자에게 요구사항 명확화 요청 |
| CRITICAL 2회 반복 | 팀 정리, 사용자에게 CRITICAL 내용 전달 및 수동 수정 요청 |
| 파일 시스템 오류 | 즉시 팀 정리, 사용자에게 오류 보고 |

상충 산출물은 삭제하지 않고 `_workspace/`에 보존한다. 각 실행의 산출물을 타임스탬프 없이 덮어쓰되, 이전 실행은 `_workspace_prev/`로 보존된다.

## 데이터 흐름

```
사용자 요청
    → architect → _workspace/01_architect_design.md
    → implementer → 소스 파일 수정 + _workspace/02_implementer_notes.md
    → reviewer → _workspace/03_reviewer_report.md
    → orchestrator → 사용자 최종 보고
```

## 테스트 시나리오

**정상 흐름:**
1. "temperature 파라미터를 generate()에 추가해줘"
2. architect가 `InferenceEngine::generate(prompt, temperature)` 오버로드 설계
3. implementer가 `llmr_llama_generate`에 `float temperature` 추가, `llama_sampler_init_temp` 호출
4. reviewer가 sampler 교체 시 기존 greedy sampler 해제 여부 확인
5. 승인 → 사용자에게 수정 파일 목록 보고

**에러 흐름 (CRITICAL 발견):**
1. reviewer가 sampler 해제 없이 교체하는 메모리 누수를 CRITICAL로 분류
2. reviewer → implementer SendMessage로 즉시 알림
3. reviewer → orchestrator "수정 필요" 보고
4. orchestrator가 implementer에게 재작업 지시
5. implementer 수정 → reviewer 재검토 → 승인
