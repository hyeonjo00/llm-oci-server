cmake_minimum_required(VERSION 3.20)

project(llm-runtime LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(LLAMA_CPP_DIR "${CMAKE_SOURCE_DIR}/llama.cpp" CACHE PATH "Path to llama.cpp")

if (EXISTS "${LLAMA_CPP_DIR}/CMakeLists.txt")
    add_subdirectory("${LLAMA_CPP_DIR}" "${CMAKE_BINARY_DIR}/llama.cpp")
else()
    find_package(llama REQUIRED)
endif()

include(FetchContent)

FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.18.3
)
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
)
FetchContent_MakeAvailable(httplib nlohmann_json)

find_package(Threads REQUIRED)

add_executable(llm-runtime
    main.cpp
    core/inference_engine.cpp
    bindings/llama_wrapper.cpp
    server/engine_pool.cpp
    server/server.cpp
)

target_include_directories(llm-runtime PRIVATE
    "${CMAKE_SOURCE_DIR}"
    "${CMAKE_SOURCE_DIR}/core"
    "${LLAMA_CPP_DIR}/include"
    "${LLAMA_CPP_DIR}/ggml/include"
)

if (TARGET llama)
    target_link_libraries(llm-runtime PRIVATE
        llama
        httplib::httplib
        nlohmann_json::nlohmann_json
        Threads::Threads
    )
elseif (TARGET llama::llama)
    target_link_libraries(llm-runtime PRIVATE
        llama::llama
        httplib::httplib
        nlohmann_json::nlohmann_json
        Threads::Threads
    )
else()
    message(FATAL_ERROR "llama.cpp target not found")
endif()
