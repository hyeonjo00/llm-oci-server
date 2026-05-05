# Implementer Notes

## 설계 이탈 사항

없음.

## 결정 내역

### 루트 등록 위치: 생성자
라우트 등록을 `listen()`이 아닌 생성자에서 수행.
이유: SseServer 객체 생성 시점에 라우팅 설정이 완료됨을 보장.
`listen()`은 순수하게 I/O 루프만 시작하는 책임으로 분리.

### Mutex 위치: content provider 콜백
라우트 핸들러가 아닌 content provider 안에서 락을 취득.
이유: 핸들러는 JSON 검증 후 즉시 반환해야 cpphttplib 스레드풀이 다음 요청을 받을 수 있음.
블로킹 추론이 핸들러를 점유하면 서버 전체가 멈춤.

### `lock_guard` 스코프: 중괄호 블록
`sink.done()`을 뮤텍스 밖에서 호출.
이유: done()은 소켓 종료 신호로 추론과 무관. 락 점유 시간 최소화.

### nlohmann::json 초기화 구문
`{{"text", std::move(token)}}` — JSON 오브젝트 리터럴 초기화.
토큰 텍스트의 특수문자(`"`, `\`, 제어문자)를 `data.dump()`가 자동 이스케이프.

## 잠재적 이슈

- cpp-httplib `sink.write()` 반환값 미확인: 클라이언트 연결 끊김 시 false 반환 가능.
  현재 구현은 run-to-completion (반환값 무시). 설계 의도와 일치.
- `inference_mutex` 장기 점유: 긴 생성 동안 다른 요청 대기. 설계 허용 범위 내.
