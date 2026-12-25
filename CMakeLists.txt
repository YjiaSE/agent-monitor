cmake_minimum_required(VERSION 3.16)
project(codex_monitor VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(CURL REQUIRED)
find_package(Threads REQUIRED)

add_library(codex_monitor_core STATIC
    src/json.cpp
    src/crypto.cpp
    src/account_store.cpp
    src/codex_api.cpp
    src/oauth_login.cpp
    src/monitor.cpp
    src/tui.cpp
    src/app.cpp
)

target_include_directories(codex_monitor_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(codex_monitor_core PUBLIC CURL::libcurl Threads::Threads)
target_compile_options(codex_monitor_core PRIVATE
    -Wall -Wextra -Wpedantic -Wno-unused-parameter
)

add_executable(cw src/main.cpp)
target_link_libraries(cw PRIVATE codex_monitor_core)
target_compile_options(cw PRIVATE
    -Wall -Wextra -Wpedantic -Wno-unused-parameter
)

enable_testing()
add_executable(codex_monitor_tests tests/test_core.cpp)
target_link_libraries(codex_monitor_tests PRIVATE codex_monitor_core)
target_compile_options(codex_monitor_tests PRIVATE
    -Wall -Wextra -Wpedantic -Wno-unused-parameter
)
add_test(NAME codex_monitor_tests COMMAND codex_monitor_tests)
