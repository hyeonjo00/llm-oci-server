# Implementer Notes: Timeout Accuracy + SSE Allocation Fix

## 수정된 파일

| 파일 | 상태 |
|------|------|
| `server/server.cpp` | 수정 완료 |
| 기타 | 미수정 |

## 변경 내용

### Fix 1: start_time mutex 내부로 이동 (line 105)
- `start_time`, `timed_out`, `cancelled` 세 변수를 `lock_guard` 블록 밖에서 안으로 이동
- 람다 캡처 리스트 `[&sink, &start_time, &timed_out, &cancelled]` 변경 없음 (같은 블록 내 정의)
- 효과: mutex 대기 시간이 30초 타임아웃에서 제외됨

### Fix 2: sse_event 내부 최적화 (line 18-28)
- `operator+` 체인 제거 → `reserve` + `append` 시퀀스
- `payload = data.dump()` 먼저 확보 → 크기 계산 후 단일 `reserve`
- 임시 `std::string` 생성 4회 → 0회

### Fix 3: token_sse_event 추가 (line 30-38)
- 토큰 전용 SSE 포맷 함수
- `nlohmann::json(text).dump()` 로 이스케이프만 처리 (json 객체 생성 없음)
- 콜백 내 `sse_event("token", {{"text", std::move(token)}})` → `token_sse_event(token)` 교체
- `std::move` 제거: `const std::string &` 수신이므로 불필요

## 설계 문서와의 차이

없음.
