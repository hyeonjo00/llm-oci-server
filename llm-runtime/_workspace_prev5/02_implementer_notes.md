# Implementer Notes

## 설계 이탈 사항

없음.

## 결정 내역

- trampoline 본문(`(*fn)(std::string(sv))`) 변경 없음:
  `std::string(sv)` rvalue가 `void(std::string)` 파라미터로 이동된다.
  이전엔 const ref에 바인딩됐지만 이제 소유권 이동이 명시적.
  코드 변경 없이 타입 변경만으로 의미론이 달라지는 부분.

## 잠재적 이슈

없음. llama_wrapper.cpp 미수정.
