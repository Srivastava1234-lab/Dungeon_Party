cmake_minimum_required(VERSION 3.20)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)
project(Dungeon_Party LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)

if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

# External Libraries: GLFW, GLM, nlohmann/json

# Only build the GLFW library itself (no docs/tests/examples), and use X11 on Linux
set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE) # the release zip only needs our programs

FetchContent_Declare(
        glfw
        URL https://github.com/glfw/glfw/archive/refs/tags/3.4.tar.gz
)
FetchContent_MakeAvailable(glfw)

FetchContent_Declare(
        glm
        URL https://github.com/g-truc/glm/archive/refs/tags/0.9.9.8.tar.gz
)
FetchContent_MakeAvailable(glm)

# nlohmann/json for SCRUM-5 data loading
FetchContent_Declare(
        json
        URL      https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
        URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
)
FetchContent_MakeAvailable(json)

#IMGUI //ss
FetchContent_Declare(
        imgui
        GIT_REPOSITORY https://github.com/ocornut/imgui.git
        GIT_TAG        v1.91.5
)
FetchContent_MakeAvailable(imgui)

add_library(imgui STATIC
        ${imgui_SOURCE_DIR}/imgui.cpp
        ${imgui_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_SOURCE_DIR}/imgui_demo.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_link_libraries(imgui PUBLIC glfw)

add_library(glad_lib STATIC external/glad/src/glad.c)
target_include_directories(glad_lib PUBLIC external/glad/include)

add_library(game_data STATIC
        src/GameData.cpp
        src/AppPaths.cpp
)
target_include_directories(game_data PUBLIC include)
target_link_libraries(game_data PRIVATE nlohmann_json::nlohmann_json)
target_compile_definitions(game_data PRIVATE
        DUNGEON_PARTY_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data"
)

# ===================== Online play & Game Logic Libraries =====================

# ENet: small reliable-UDP networking library
FetchContent_Declare(
        enet
        URL      https://github.com/lsalzman/enet/archive/refs/tags/v1.3.18.tar.gz
        URL_HASH SHA256=28603c895f9ed24a846478180ee72c7376b39b4bb1287b73877e5eae7d96b0dd
)
FetchContent_MakeAvailable(enet)
target_include_directories(enet PUBLIC ${enet_SOURCE_DIR}/include)
if(WIN32)
    target_link_libraries(enet ws2_32 winmm)
endif()

# The game rules as one library, shared by the game, server, and tests
add_library(game_logic STATIC
        src/Card.cpp
        src/DungeonMaster.cpp
        src/GameState.cpp
        src/Hero.cpp
        src/Match.cpp
        src/Monster.cpp
        src/Player.cpp
        src/Trap.cpp
        src/Warrior.cpp
        src/Healer.cpp
        src/Wizard.cpp
        src/TimedEffects.cpp
        src/SwarmManager.cpp
)
target_include_directories(game_logic PUBLIC include)
target_link_libraries(game_logic PUBLIC nlohmann_json::nlohmann_json)

# Client-side networking
add_library(net_client STATIC net/NetClient.cpp)
target_include_directories(net_client PUBLIC net)
target_link_libraries(net_client PUBLIC enet nlohmann_json::nlohmann_json)

# Room logic as a library (embedded directly into the game for Listen Server hosting!)
add_library(room_server STATIC server/RoomServer.cpp server/AccountStore.cpp server/PasswordHasher.cpp)
target_include_directories(room_server PUBLIC server)
target_link_libraries(room_server PUBLIC enet nlohmann_json::nlohmann_json game_logic game_data)

# SQLite for saved match results (SCRUM-66/67/69).
# Uses the system library when there is one (macOS, Linux with libsqlite3-dev). Windows has none,
# so then the official single-file SQLite source (the "amalgamation") is downloaded and built,
# like GLFW and ENet above. -DDUNGEON_PARTY_BUNDLED_SQLITE=ON forces the bundled copy everywhere.
option(DUNGEON_PARTY_BUNDLED_SQLITE "Build SQLite from source instead of using the system library" OFF)
if(NOT DUNGEON_PARTY_BUNDLED_SQLITE)
    find_package(SQLite3 QUIET)
endif()
# One name for the rest of this file, whatever provides SQLite:
# CMake 4.1+ calls the system target SQLite3::SQLite3, older versions SQLite::SQLite3.
add_library(dungeon_party_sqlite INTERFACE)
if(TARGET SQLite3::SQLite3)
    target_link_libraries(dungeon_party_sqlite INTERFACE SQLite3::SQLite3)
    message(STATUS "SQLite: using the system library")
elseif(TARGET SQLite::SQLite3)
    target_link_libraries(dungeon_party_sqlite INTERFACE SQLite::SQLite3)
    message(STATUS "SQLite: using the system library")
else()
    set(DUNGEON_PARTY_SQLITE_URL "https://www.sqlite.org/2024/sqlite-amalgamation-3460100.zip"
        CACHE STRING "Download address of the SQLite amalgamation (zip or tar with sqlite3.c and sqlite3.h)")
    message(STATUS "SQLite: no system library found - building it from ${DUNGEON_PARTY_SQLITE_URL}")
    FetchContent_Declare(
            sqlite_amalgamation
            URL ${DUNGEON_PARTY_SQLITE_URL}
            DOWNLOAD_EXTRACT_TIMESTAMP TRUE
            SOURCE_SUBDIR no-cmake-here  # only download; the library is defined right below
    )
    FetchContent_MakeAvailable(sqlite_amalgamation)
    add_library(sqlite3_bundled STATIC "${sqlite_amalgamation_SOURCE_DIR}/sqlite3.c")
    target_include_directories(sqlite3_bundled PUBLIC "${sqlite_amalgamation_SOURCE_DIR}")
    target_compile_definitions(sqlite3_bundled PRIVATE SQLITE_OMIT_LOAD_EXTENSION SQLITE_THREADSAFE=1)
    if(UNIX)
        find_package(Threads REQUIRED)
        target_link_libraries(sqlite3_bundled PUBLIC Threads::Threads)
    endif()
    target_link_libraries(dungeon_party_sqlite INTERFACE sqlite3_bundled)
endif()
set(match_results_migration "${CMAKE_CURRENT_SOURCE_DIR}/database/migrations/001_match_results.sql")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${match_results_migration}")
file(READ "${match_results_migration}" match_results_sql)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/MatchResultsMigration.h"
        "inline constexpr char matchResultsMigration[] = R\"SQL(${match_results_sql})SQL\";\n")
add_library(match_result_store STATIC server/MatchResultStore.cpp)
target_include_directories(match_result_store PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(match_result_store PUBLIC room_server PRIVATE dungeon_party_sqlite)

set(DUNGEON_PARTY_DEFAULT_SERVER "" CACHE STRING "Optional default server host[:port] pre-filled in the client")

# Main Unified Game Executable (Local + Listen Server Host + Online Join)
add_executable(${PROJECT_NAME}
        main.cpp
        src/Renderer.cpp
        src/CharacterAnimations.cpp
        src/Audio.cpp
        include/stb_image.h
)
target_link_libraries(${PROJECT_NAME} PRIVATE
        net_client
        match_result_store
        game_data
        game_logic
        glfw
        glm::glm
        glad_lib
        imgui
        nlohmann_json::nlohmann_json
)
if(UNIX AND NOT APPLE)
    target_link_libraries(${PROJECT_NAME} PRIVATE dl pthread m) # miniaudio on Linux
endif()
target_compile_definitions(${PROJECT_NAME} PRIVATE
        DUNGEON_PARTY_PROJECT_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        DUNGEON_PARTY_DEFAULT_SERVER="${DUNGEON_PARTY_DEFAULT_SERVER}"
)

# Windows: a normal desktop program (no black console window next to the game).
if(WIN32)
    set_target_properties(${PROJECT_NAME} PROPERTIES WIN32_EXECUTABLE ON)
    if(MSVC)
        target_link_options(${PROJECT_NAME} PRIVATE /ENTRY:mainCRTStartup) # keep using main()
    endif()
endif()
# MinGW: put the C++ runtime inside the .exe, so players don't need extra DLLs.
if(MINGW)
    target_link_options(${PROJECT_NAME} PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# ===================== Release package =====================
# "cmake --build build --target package" (or: cd build && cpack) makes a zip with the game, the
# dedicated server and everything they load at run time. The game looks for assets/ and data/
# next to the program first (include/AppPaths.h), so the unzipped folder runs on any computer.
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION . COMPONENT game)
install(DIRECTORY assets/ DESTINATION assets COMPONENT game
        REGEX "/assets/animations(/|$)" EXCLUDE  # older copy; the game uses assets/Visuals/animations
        PATTERN "*.gif" EXCLUDE            # previews of the animations, not used by the game
        PATTERN "Hit_Red_Only*" EXCLUDE)
install(DIRECTORY data/ DESTINATION data COMPONENT game PATTERN "README.md" EXCLUDE)
install(FILES README.md CREDITS.md DESTINATION . COMPONENT game)
set(CPACK_PACKAGE_NAME "DungeonParty")
set(CPACK_PACKAGE_VERSION "1.0.0")
set(CPACK_GENERATOR "ZIP")
# Only the "game" component: leaves out the headers and libraries ENet would install.
set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${PROJECT_NAME};game;/")
set(CPACK_INCLUDE_TOPLEVEL_DIRECTORY ON)
set(CPACK_PACKAGE_FILE_NAME "DungeonParty-${CMAKE_SYSTEM_NAME}")
include(CPack)

# Optional standalone executables & tests
add_executable(console_game console_main.cpp)
target_link_libraries(console_game PRIVATE game_logic game_data)

add_executable(validate_data tools/validate_data.cpp)
target_link_libraries(validate_data PRIVATE game_data)

enable_testing()
add_test(NAME data_validation COMMAND validate_data)

add_executable(combat_tests tests/combat_tests.cpp)
target_include_directories(combat_tests PRIVATE include)
target_link_libraries(combat_tests PRIVATE game_logic)
foreach(case_name attack_damage invalid_targets monster_damage victory round_limit)
    add_test(NAME combat_${case_name} COMMAND combat_tests ${case_name})
endforeach()

add_executable(dungeon_server server/server_main.cpp)
target_link_libraries(dungeon_server PRIVATE match_result_store)
install(TARGETS dungeon_server RUNTIME DESTINATION . COMPONENT game)
if(MINGW)
    target_link_options(dungeon_server PRIVATE -static -static-libgcc -static-libstdc++)
endif()

add_executable(match_result_tests tests/match_result_tests.cpp)
target_link_libraries(match_result_tests PRIVATE match_result_store)
add_test(NAME match_results_by_id COMMAND match_result_tests)

add_executable(match_history_tests tests/match_history_tests.cpp)
target_link_libraries(match_history_tests PRIVATE match_result_store dungeon_party_sqlite)
add_test(NAME match_history COMMAND match_history_tests)

# SCRUM-46 (partial): current DM attack cards and queued monster actions.
# Links game_logic instead of listing the source files, so new game files (like the hero
# subclasses) are picked up automatically.
add_executable(monster_card_tests tests/monster_card_tests.cpp)
target_link_libraries(monster_card_tests PRIVATE game_logic)
foreach(case_name deferred_damage order mana turn_authority invalid_targets invalid_cards turn_limit queue_cleared defeated_participants match_end spell_targets frost_bolt scheduled_boss)
    add_test(NAME monster_card_${case_name} COMMAND monster_card_tests ${case_name})
endforeach()

add_executable(net_tests tests/net_tests.cpp)
target_link_libraries(net_tests PRIVATE match_result_store net_client)
add_test(NAME network COMMAND net_tests)

# SCRUM-59: existing card interaction checks, including Release builds.
foreach(test_name shield_test weakness_test support_card_test burn_test model_tests)
    add_executable(${test_name} tests/${test_name}.cpp)
    target_link_libraries(${test_name} PRIVATE game_logic)
    if(MSVC)
        target_compile_options(${test_name} PRIVATE /UNDEBUG)
    else()
        target_compile_options(${test_name} PRIVATE -UNDEBUG)
    endif()
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()
add_executable(buff_tests tests/buff_tests.cpp)
target_link_libraries(buff_tests PRIVATE game_logic game_data)
add_test(NAME battle_cry COMMAND buff_tests)

add_executable(card_data_tests tests/card_data_tests.cpp)
target_link_libraries(card_data_tests PRIVATE game_data nlohmann_json::nlohmann_json)
foreach(case_name valid_effects missing_file malformed_json structure required_fields field_types numbers ids enums deck_references)
    add_test(NAME card_data_${case_name} COMMAND card_data_tests ${case_name} "${CMAKE_CURRENT_SOURCE_DIR}/data")
endforeach()

add_executable(healing_tests tests/healing_tests.cpp)
target_link_libraries(healing_tests PRIVATE game_logic)
foreach(case_name amount max_cap full_health nonpositive large_amount card_effect role_and_target)
    add_test(NAME healing_${case_name} COMMAND healing_tests ${case_name})
endforeach()

# Sprint 3 task 38: register the remaining existing test programs.
add_executable(drawing_mana_tests tests/drawing_mana_tests.cpp)
target_link_libraries(drawing_mana_tests PRIVATE game_logic)
foreach(case_name drawing mana_boundaries spending_turns rejected_play)
    add_test(NAME drawing_mana_${case_name} COMMAND drawing_mana_tests ${case_name})
endforeach()

add_executable(turn_indicator_tests tests/turn_indicator_tests.cpp)
target_link_libraries(turn_indicator_tests PRIVATE game_logic)
add_test(NAME turn_indicator COMMAND turn_indicator_tests)

# Swarms and the Dungeon Master's boss (levels with "swarms")
add_executable(swarm_tests tests/swarm_tests.cpp)
target_link_libraries(swarm_tests PRIVATE game_logic)
add_test(NAME swarms COMMAND swarm_tests)

# Player accounts: password hashing and the accounts file
add_executable(account_tests tests/account_tests.cpp)
target_link_libraries(account_tests PRIVATE room_server)
add_test(NAME accounts COMMAND account_tests)
