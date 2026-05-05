# Reviewer Report: Move-Only Lease Capture Fix

## 결론
APPROVED

---

## CRITICAL
없음

---

## MAJOR
없음

---

## WARN

### W1. 불필요한 `mutable` 한정자 (server.cpp:113)
```cpp
[lease_ptr, prompt, max_tokens]
(size_t, httplib::DataSink & sink) mutable {
```
람다 내부에서 캡처된 변수(`lease_ptr`, `prompt`, `max_tokens`) 중 어느 것도 수정되지 않는다.
`mutable`은 컴파일 오류나 경고를 유발하지 않으므로 무해하지만, 코드를 읽는 사람에게
"캡처 변수 중 하나가 수정된다"는 거짓 신호를 준다. 제거를 권장한다.

### W2. `ContentProviderAdapter` 내부 복사 저장 (httplib.h:5585)
```cpp
// httplib 내부 (읽기 전용 참고)
explicit ContentProviderAdapter(ContentProviderWithoutLength &&content_provider)
    : content_provider_(content_provider)  // 이동이 아닌 복사
```
`std::move(provider)`로 전달된 `ContentProviderWithoutLength`(= `std::function`)가
`ContentProviderAdapter` 생성자에서 이동이 아닌 복사로 저장된다.
람다 크기(shared_ptr 1개 + string + int)가 작아 실질적 성능 영향은 없으나,
httplib 라이브러리 내부 구현 버그임을 문서화한다.
이 프로젝트에서 수정할 대상이 아니다.

### W3. `sink.write()` 반환값 무시 (server.cpp:139, 143, 148)
타임아웃/done/에러 이벤트 전송 시 `sink.write()`의 반환값을 확인하지 않는다.
```cpp
sink.write(timeout_event.data(), timeout_event.size()); // 반환값 무시
sink.write(done.data(), done.size());                   // 반환값 무시
sink.write(err.data(), err.size());                     // 반환값 무시
```
연결이 이미 끊어진 상태에서 마지막 이벤트를 전송할 때 쓰기 실패가 발생할 수 있다.
이는 리소스 누출을 일으키지 않으나, 로그나 진단 측면에서 개선 여지가 있다.
현재 코드 범위에서 이 패턴은 기존 설계를 유지한 것이므로 WARN 수준으로 기록한다.

---

## 체크리스트 결과

| 항목 | 결과 | 비고 |
|------|------|------|
| 1. provider 람다 복사 가능성 | PASS | `shared_ptr`(복사 가능) + `string`(복사 가능) + `int`(복사 가능) → 람다 전체 CopyConstructible. `ContentProviderWithoutLength` = `std::function<bool(size_t, DataSink&)>` 요건 충족 |
| 2. 이중 반환 불가 | PASS | `make_shared<Lease>(std::move(lease))` 1회 → 인스턴스 1개, shared_ptr ref count가 0이 될 때 정확히 1번 `~Lease()` → 1번 `release()` 호출 |
| 3. 503 후 Lease 미반환 | PASS | `!lease.available()` 분기에서의 `lease`는 `pool_ == nullptr`인 빈 Lease. `~Lease()` 소멸자 조건 `if (pool_ != nullptr)` 불성립 → `release()` 미호출 → 누출 없음 |
| 4. `std::move` 이전 `available()` 체크 순서 | PASS | line 97에서 `lease.available()` 체크, line 105에서 `std::move(lease)` 수행. 순서 올바름 |
| 5. `vector<uint8_t>`와 engine_pool.cpp 호환성 | PASS | `assign(count, true)` → `uint8_t(1)`, `if (available_[i])` → 1은 truthy, `= false` → `uint8_t(0)`, `= true` → `uint8_t(1)`. 모두 정상 동작 |
| 6. `mutable` 람다 경고/오류 여부 | PASS (WARN) | 컴파일 오류/경고 없음. 단, 캡처 변수를 실제로 수정하지 않으므로 불필요 → W1 참조 |
| 7. RAII 유지 (예외·타임아웃·연결 끊김) | PASS | 예외: 람다 스택 언와인드 시 `lease_ptr` 소멸 → `release()`. 타임아웃/취소: `sink.done()` 후 람다 종료 → `lease_ptr` 소멸 → `release()`. 연결 끊김: `shared_ptr` 소멸 경로 어느 쪽이든 보장 |
