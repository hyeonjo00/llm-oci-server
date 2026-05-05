# Reviewer Report: Multi-Engine Pool (STEP 5)

## 결론
**APPROVED**

모든 CRITICAL 체크 통과. MAJOR 이슈 없음. WARN 1건 (실질 위험 없음).

---

## CRITICAL
없음

---

## MAJOR
없음

---

## WARN

### W1: `InferenceEngine()` 기본 생성자가 `llmr_llama_create()` 를 호출하여 리소스를 즉시 할당

**위치**: `engine_pool.cpp` 생성자, `core/inference_engine.cpp:65`

`engines_.resize(count)` 는 `InferenceEngine()` 기본 생성자를 count 번 호출한다.
`InferenceEngine()` 은 즉시 `Impl` (= `llmr_llama_create()`) 를 생성한다.
이후 `for (auto & engine : engines_) { engine.load_model(model_path); }` 루프에서
하나라도 `load_model()` 이 실패하면 예외가 전파되고, 이미 `llmr_llama_create()` 로
할당된 핸들들은 `~Impl()` → `llmr_llama_destroy()` 경로로 모두 정상 정리된다.

현재 코드에서 이 동작은 **안전**하며 메모리/자원 누수가 없다. 다만 count 개의
`llmr_llama_create()` 가 `load_model()` 전에 모두 선행 호출된다는 점을 주의해야 한다.
향후 엔진 생성 비용이 높아지면 지연 초기화(lazy init) 를 고려할 수 있다. **지금은 무해.**

### W2: `std::vector<bool>` — 비트벡터 특수화

**위치**: `engine_pool.h:available_`

`std::vector<bool>` 은 C++ 표준에 의해 비트 단위로 패킹된다. 개별 요소 접근은
레퍼런스가 아닌 프록시 객체를 반환하므로 `&available_[i]` 같은 포인터 취득이 불가하며,
raw 포인터로 배열을 전달하는 API 와 혼용 시 버그를 유발한다.

그러나 현재 코드에서 `available_[i]`는 오직 `bool` 값 읽기/쓰기에만 사용되고,
모든 접근이 `mutex_` 보호 하에 이루어지므로 **스레드 안전성과 정확성에 문제없다.**
향후 안전성을 위해 `std::vector<uint8_t>` 또는 `std::array<bool, 4>` 로 교체할 수 있다.

---

## INFO

### I1: `try_checkout()` 내 mutex 보유 구간이 최소화되어 있음 — 양호

`lock_guard` 가 유지되는 동안 수행되는 작업은 O(N) 탐색 (N ≤ 4) 과
`available_[i] = false` 단 1회 쓰기뿐이다. `Lease` 생성자는 포인터·인덱스 저장만
수행하므로 mutex 내에서 안전하다. 추론 실행은 mutex 밖에서 이루어진다. 우수한 설계.

### I2: 이동 대입 연산자의 이중 반환 방지 — 양호

```cpp
Lease & Lease::operator=(Lease && other) noexcept {
    if (this != &other) {
        if (pool_ != nullptr) {
            pool_->release(index_);   // 기존 보유 엔진 먼저 반환
        }
        pool_  = other.pool_;
        index_ = other.index_;
        other.pool_ = nullptr;
    }
    return *this;
}
```

자기 대입 방지 (`this != &other`) 와 기존 보유 엔진 선반환이 모두 구현되어 있다.
이중 `release()` 호출 가능성 없음.

### I3: `!lease.available()` 체크가 `std::move(lease)` 이전에 수행됨 — 양호

`server.cpp` 에서:
```cpp
auto lease = pool_.try_checkout();
if (!lease.available()) {          // ① 이동 전 확인
    res.status = 503;
    ...
    return;
}
// ... SSE 헤더 설정 ...
[lease = std::move(lease), ...]    // ② 이동 후 사용
```

이동 후 원본 `lease.pool_ == nullptr` 이 되므로 `available()` 확인을 이동 전에 하는
순서가 필수인데, 코드가 이를 올바르게 준수하고 있다.

### I4: CLI 모드 완전 유지 — 양호

`main.cpp` 의 `argc == 2` 분기는 `InferenceEngine` 을 직접 사용하며 `EnginePool` 에
의존하지 않는다. 서버 관련 변경이 CLI 모드에 영향을 주지 않는다.

### I5: 풀 크기 이중 검증의 역할 분리 — 양호

`main.cpp` 에서 `workers < 1 || workers > 4` 검증 → 사용자 친화적 오류 메시지 출력 후
조기 종료. `EnginePool` 생성자에서 동일 범위 재검증 → 라이브러리 방어적 프로그래밍.
두 레이어 모두 동작하며 서로를 보완한다.

---

## 체크리스트 결과

| 항목 | 분류 | 결과 | 비고 |
|------|------|------|------|
| try_checkout() TOCTOU 없음 (mutex 내 available_[i]=false) | CRITICAL | PASS | lock_guard 보유 중 원자적 수행 |
| RAII 보장: 예외 시 Lease 소멸자 호출 | CRITICAL | PASS | 람다 소멸 시 ~Lease() → release() 보장 |
| 데드락 없음 (동일 스레드 중첩 lock 없음) | CRITICAL | PASS | try_checkout과 release는 다른 스레드/시점에 호출 |
| try_checkout() 블로킹 없이 즉시 반환 | CRITICAL | PASS | 빈 Lease{} 즉시 반환 |
| 전역 inference_mutex 제거 확인 | CRITICAL | PASS | Impl에 svr만 존재 |
| CLI 모드 (argc==2) InferenceEngine 직접 사용 | CRITICAL | PASS | 완전 유지 |
| available() 체크가 std::move 이전에 수행 | CRITICAL | PASS | server.cpp 순서 정확 |
| workers 범위 검증 (main + EnginePool 이중) | MAJOR | PASS | 양쪽 모두 1≤N≤4 검증 |
| 503 응답 형식 {"error":"all inference workers are busy"} | MAJOR | PASS | 정확히 일치 |
| 이동 대입 이중 반환 방지 | MAJOR | PASS | 기존 보유 엔진 선반환 후 소유권 교체 |
| engines_.resize + load_model 실패 시 정리 | MAJOR | PASS | RAII로 이미 로드된 엔진 소멸자 정리 |
| InferenceEngine 기본 생성자 존재 | WARN | PASS | inference_engine.cpp:65 확인 |
| vector<bool> thread safety | WARN | PASS | mutex 보호로 무관 |
