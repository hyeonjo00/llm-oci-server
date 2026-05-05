# Implementer Notes: Move-Only Lease Capture Fix

## 적용된 변경

사용자 IDE/린터가 두 파일을 이미 수정함. 설계 문서와 일치 확인.

### server/server.cpp
- `#include <memory>` 추가 (line 7)
- `auto lease_ptr = std::make_shared<EnginePool::Lease>(std::move(lease));` 삽입 (503 체크 이후)
- 람다 캡처: `[lease = std::move(lease), ...]` → `[lease_ptr, prompt, max_tokens]`
- 람다 본문: `lease.engine()` → `lease_ptr->engine()`
- `mutable` 유지 (불필요하지만 무해)

### server/engine_pool.h
- `#include <cstdint>` 추가 (line 3)
- `std::vector<bool>` → `std::vector<std::uint8_t>` (line 42)

### server/engine_pool.cpp
- 미수정. `available_.assign(count, true)`, `available_[i]`, `= false/true` 모두
  `std::uint8_t`와 암묵적 변환으로 정상 동작.
