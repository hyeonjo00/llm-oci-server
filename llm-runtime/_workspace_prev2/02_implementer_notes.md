# Implementer Notes

## 설계 이탈 사항

없음.

## 결정 내역

- inference_engine.cpp에 `<string_view>`를 명시적으로 추가: 헤더 경유로도 사용 가능하지만
  직접 `std::string_view`를 사용하는 번역 단위이므로 명시하는 것이 올바름.
- main.cpp에 `<string_view>` 추가: `[](std::string_view token)` 람다에서 직접 사용.

## 잠재적 이슈

없음. llama_wrapper.cpp 미수정, C 인터페이스 변경 없음.
