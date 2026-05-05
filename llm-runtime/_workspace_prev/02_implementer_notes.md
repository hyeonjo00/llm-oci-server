# Implementer Notes

## 설계 이탈 사항

없음.

## 결정 내역

- `<iterator>` 유지: `std::istreambuf_iterator<char>`로 stdin 전체 읽기에 사용됨
- `<string>` 유지: `std::string prompt` 선언에 필요
- `<functional>` main.cpp에 추가 불필요: `inference_engine.h`가 이미 include하므로 헤더 경유로 사용 가능

## 잠재적 이슈

없음. inference_engine.h/cpp는 이미 올바르게 구현되어 있었음.
