# Architect Design: Move-Only Lease Capture Fix

## Summary

`set_chunked_content_provider`의 content provider는 cpp-httplib 내부에서
`std::function`으로 저장된다. `std::function`은 복사 가능한 callable만 수용하므로,
move-only 타입(`EnginePool::Lease`)을 직접 이동 캡처한 람다는 컴파일 실패 또는
런타임 UB를 유발한다.

## Fix 1 — provider 람다 복사 가능하게 만들기 (server/server.cpp)

`Lease`를 `std::shared_ptr<EnginePool::Lease>`로 래핑하여 람다에 값 캡처.
`shared_ptr`는 복사 가능 → 람다 복사 가능 → `std::function` 저장 적법.

변경 전:
```cpp
[lease = std::move(lease), prompt, max_tokens](...) mutable { ... }
```

변경 후:
```cpp
auto lease_ptr = std::make_shared<EnginePool::Lease>(std::move(lease));
[lease_ptr, prompt, max_tokens](...) mutable { ... }
// lease_ptr->engine().generate_stream(...)
```

RAII 유지: `shared_ptr` ref count가 0이 될 때 `Lease` 소멸자 → `release()` 호출.
이중 반환 없음: 요청당 `make_shared` 1회 → `Lease` 인스턴스 1개.

`#include <memory>` 추가.

## Fix 2 — vector<bool> 제거 (server/engine_pool.h)

`std::vector<bool>`은 비트 단위로 패킹되는 특수화 타입으로,
`operator[]`가 프록시 객체를 반환하여 `bool &` 참조가 불가능하고
thread-safety 분석이 어렵다.

변경 전:
```cpp
std::vector<bool> available_;
```

변경 후:
```cpp
std::vector<std::uint8_t> available_;
```

`#include <cstdint>` 추가.
`engine_pool.cpp`의 `available_[i]`, `= true/false` 등은 `uint8_t`와 호환 — 무수정.

## 변경 파일

| 파일 | 변경 |
|------|------|
| `server/server.cpp` | `#include <memory>`, `lease_ptr` 래핑, 람다 캡처 교체 |
| `server/engine_pool.h` | `#include <cstdint>`, `vector<bool>` → `vector<uint8_t>` |
| `server/engine_pool.cpp` | 미수정 |
