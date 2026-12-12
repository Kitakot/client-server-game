find_package(OpenSSL 3 REQUIRED COMPONENTS Crypto)
add_library(game_security SHARED security/game_security.cpp)
target_compile_definitions(game_security PRIVATE GAME_SECURITY_BUILD)
target_include_directories(game_security PUBLIC ${PROJECT_SOURCE_DIR})
target_link_libraries(game_security PRIVATE OpenSSL::Crypto)

option(PR7_WITH_STEAM "Build real Steamworks backend (requires licensed SDK)" OFF)
set(STEAM_SDK_ROOT "" CACHE PATH "Steamworks SDK directory")
if(PR7_WITH_STEAM)
    if(NOT EXISTS "${STEAM_SDK_ROOT}/public/steam/steam_api.h")
        message(FATAL_ERROR "Steam SDK not found. Set STEAM_SDK_ROOT; no fake Steam backend will be used.")
    endif()
    add_library(steam_api SHARED IMPORTED)
    if(WIN32)
        set_target_properties(steam_api PROPERTIES
            IMPORTED_IMPLIB "${STEAM_SDK_ROOT}/redistributable_bin/win64/steam_api64.lib"
            IMPORTED_LOCATION "${STEAM_SDK_ROOT}/redistributable_bin/win64/steam_api64.dll")
    else()
        set_target_properties(steam_api PROPERTIES IMPORTED_LOCATION
            "${STEAM_SDK_ROOT}/redistributable_bin/linux64/libsteam_api.so")
    endif()
    add_library(pr7_steam SHARED steam/pr7_steam.cpp)
    target_include_directories(pr7_steam PRIVATE "${STEAM_SDK_ROOT}/public")
    target_link_libraries(pr7_steam PRIVATE steam_api)
else()
    add_library(pr7_steam SHARED steam/pr7_unavailable.cpp)
    message(STATUS "PR7: IP transport enabled; Steam profile will report unavailable")
endif()
target_compile_definitions(pr7_steam PRIVATE PR7_BUILD)
target_include_directories(pr7_steam PUBLIC ${PROJECT_SOURCE_DIR})
add_executable(pr7_server server/pr7_main.cpp)
target_link_libraries(pr7_server PRIVATE protocol transport game_security pr7_steam)
if(UNIX)
    set_target_properties(pr7_server pr7_steam game_security PROPERTIES
        BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
endif()

# Runtime DLLs needed next to the executable; OpenSSL's Windows import target may be UNKNOWN.
if(WIN32)
    if(PR7_WITH_STEAM)
        add_custom_command(TARGET pr7_server POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:steam_api>" "$<TARGET_FILE_DIR:pr7_server>")
    endif()
    find_file(PR7_CRYPTO_DLL NAMES libcrypto-3-x64.dll libcrypto-3.dll
        HINTS "${OPENSSL_ROOT_DIR}" "${OPENSSL_ROOT_DIR}/bin")
    if(PR7_CRYPTO_DLL)
        add_custom_command(TARGET game_security POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${PR7_CRYPTO_DLL}" "$<TARGET_FILE_DIR:game_security>")
        install(FILES "${PR7_CRYPTO_DLL}" DESTINATION .)
    endif()
endif()
install(TARGETS pr7_server pr7_steam game_security RUNTIME DESTINATION . LIBRARY DESTINATION .)
if(PR7_WITH_STEAM)
    install(FILES "$<TARGET_FILE:steam_api>" DESTINATION .)
endif()
if(BUILD_TESTING)
    add_executable(pr7_room_tests tests/pr7_room_tests.cpp)
    target_link_libraries(pr7_room_tests PRIVATE protocol)
    add_test(NAME pr7_room COMMAND pr7_room_tests)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_test(NAME security_smoke COMMAND ${Python3_EXECUTABLE}
        ${PROJECT_SOURCE_DIR}/tests/security_smoke.py --dll $<TARGET_FILE:game_security>)
    add_test(NAME pr7_ip_integration COMMAND ${Python3_EXECUTABLE}
        ${PROJECT_SOURCE_DIR}/tests/pr7_ip_integration.py --server $<TARGET_FILE:pr7_server>
        --crypto $<TARGET_FILE:game_security>)
    set_tests_properties(pr7_ip_integration PROPERTIES RUN_SERIAL TRUE TIMEOUT 35)
endif()
