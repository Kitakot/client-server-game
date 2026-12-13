cmake_minimum_required(VERSION 3.16)
project(client_server_game)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# protocol — только заголовок, поэтому INTERFACE-библиотека.
add_library(protocol INTERFACE)
target_include_directories(protocol INTERFACE ${CMAKE_SOURCE_DIR})

add_library(telemetry telemetry/telemetry.cpp telemetry/csv_log.cpp)
target_include_directories(telemetry PUBLIC ${CMAKE_SOURCE_DIR})

add_library(transport transport/udp_socket.cpp)
target_include_directories(transport PUBLIC ${CMAKE_SOURCE_DIR})
if (WIN32)
    target_link_libraries(transport PUBLIC ws2_32)
endif()

add_library(reliability
    reliability/reliable_channel.cpp
    reliability/adaptive_timeout.cpp
    reliability/dedup_window.cpp
    reliability/delivery_log.cpp)
target_include_directories(reliability PUBLIC ${CMAKE_SOURCE_DIR})

find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
add_library(game_security SHARED security/game_security.cpp)
target_compile_definitions(game_security PRIVATE GAME_SECURITY_BUILD)
target_include_directories(game_security PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(game_security PRIVATE OpenSSL::Crypto)

add_executable(server server/main.cpp)
target_link_libraries(server PRIVATE protocol transport reliability game_security)

add_executable(client client/main.cpp)
target_link_libraries(client PRIVATE protocol telemetry transport)

add_executable(reliable_client client/reliable_client.cpp)
target_link_libraries(reliable_client PRIVATE protocol reliability transport)

include(CTest)
if(BUILD_TESTING)
include(FetchContent)
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG v3.5.2
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(Catch2)

add_executable(tests
    tests/protocol_tests.cpp
    tests/telemetry_tests.cpp
    tests/test_reliable_channel.cpp
    tests/test_adaptive_timeout.cpp
    tests/test_dedup_window.cpp
    tests/test_delivery_log.cpp
    tests/test_order_book.cpp
    tests/test_prediction.cpp
    tests/test_replication_lab.cpp
    )
target_link_libraries(tests PRIVATE protocol telemetry reliability Catch2::Catch2WithMain)

enable_testing()
# Каждый TEST_CASE регистрируется в ctest как отдельный тест.
list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)
include(Catch)
catch_discover_tests(tests)
<<<<<<< HEAD

# Проверка C ABI подключается после добавления скрипта тестировщиком.
if (EXISTS "${CMAKE_SOURCE_DIR}/tests/security_smoke.py")
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME security_smoke
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/security_smoke.py
                --dll $<TARGET_FILE:game_security>)
=======
endif()

option(PR7 "Build dedicated server for practice 7" OFF)
if(PR7)
    include(deploy/pr7.cmake)
>>>>>>> 49e4bbe2bca833baea09263bbf6d25c48ff6af94
endif()
