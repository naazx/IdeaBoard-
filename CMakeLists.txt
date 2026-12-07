cmake_minimum_required(VERSION 3.16)
project(IdeaBoard LANGUAGES CXX)

# Власник: Назар. Кожен учасник лише додає свої .cpp у свою папку:
# CMake підхоплює їх автоматично (file GLOB), правити цей файл для цього не треба.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -pedantic)

find_package(Threads REQUIRED)

# ---------- common/ (Ілля: protocol, net; Ростик: journal, clock) ----------
file(GLOB COMMON_SOURCES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/common/*.cpp)
if(COMMON_SOURCES)
    add_library(ideaboard_common STATIC ${COMMON_SOURCES})
    target_include_directories(ideaboard_common PUBLIC ${CMAKE_SOURCE_DIR})
    target_link_libraries(ideaboard_common PUBLIC Threads::Threads)
else()
    # Поки в common/ немає .cpp (лише заголовки або нічого) — бібліотека без коду.
    add_library(ideaboard_common INTERFACE)
    target_include_directories(ideaboard_common INTERFACE ${CMAKE_SOURCE_DIR})
    target_link_libraries(ideaboard_common INTERFACE Threads::Threads)
endif()

# Виконуваний файл з усіх .cpp у папці, крім *_selftest.cpp.
function(ideaboard_executable name dir)
    file(GLOB sources CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/${dir}/*.cpp)
    list(FILTER sources EXCLUDE REGEX ".*_selftest\\.cpp$")
    add_executable(${name} ${sources})
    target_link_libraries(${name} PRIVATE ideaboard_common)
    # Усі програми лежать поруч у build/, щоб сервер знаходив ./tally.
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
endfunction()

ideaboard_executable(server server)   # Назар (+ helper_link — Арсен)
ideaboard_executable(client client)   # Ілля
ideaboard_executable(tally  tally)    # Арсен
ideaboard_executable(bench  bench)    # Ростик

# ---------- модульні самоперевірки (без мережі й процесів) ----------
enable_testing()

add_executable(board_selftest server/board.cpp server/board_selftest.cpp)
target_include_directories(board_selftest PRIVATE ${CMAKE_SOURCE_DIR})
set_target_properties(board_selftest PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME board_selftest COMMAND board_selftest)

# Самотести Іллі (common/selftest/ не потрапляє в GLOB common/*.cpp — так і має бути).
add_executable(protocol_selftest common/protocol.cpp common/selftest/protocol_selftest.cpp)
target_include_directories(protocol_selftest PRIVATE ${CMAKE_SOURCE_DIR})
set_target_properties(protocol_selftest PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME protocol_selftest COMMAND protocol_selftest)

add_executable(net_selftest common/net.cpp common/selftest/net_selftest.cpp)
target_include_directories(net_selftest PRIVATE ${CMAKE_SOURCE_DIR})
target_link_libraries(net_selftest PRIVATE Threads::Threads)
set_target_properties(net_selftest PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME net_selftest COMMAND net_selftest)

# Самотест розбору команд клієнта (client/*_selftest.cpp не потрапляє в ціль client).
add_executable(command_selftest client/command.cpp client/command_selftest.cpp)
target_include_directories(command_selftest PRIVATE ${CMAKE_SOURCE_DIR})
set_target_properties(command_selftest PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
add_test(NAME command_selftest COMMAND command_selftest)
