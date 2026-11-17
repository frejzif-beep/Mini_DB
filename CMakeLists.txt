# =====================================================================
#  MiniDB — мини-СУБД на C++20
#  Сборка: cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug
#          cmake --build build -j
# =====================================================================
cmake_minimum_required(VERSION 3.20...4.3)

project(minidb
    VERSION 0.1.0
    DESCRIPTION "MiniDB - a small relational database engine written in C++20"
    LANGUAGES CXX
)

# ---------------------------------------------------------------------
#  Глобальные настройки
# ---------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# По умолчанию Debug, если тип сборки не задан
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "Тип сборки" FORCE)
endif()

option(MINIDB_BUILD_TESTS "Собирать unit/integration тесты" ON)
option(MINIDB_BUILD_BENCH "Собирать бенчмарки" OFF)
option(MINIDB_WERROR "Считать предупреждения компилятора ошибками" OFF)
option(MINIDB_ENABLE_SANITIZERS "Включить ASan/UBSan (GCC/Clang)" OFF)

# ---------------------------------------------------------------------
#  Предупреждения компилятора
# ---------------------------------------------------------------------
add_library(minidb_warnings INTERFACE)

if(MSVC)
    target_compile_options(minidb_warnings INTERFACE
        /W4
        /permissive-
        /Zc:__cplusplus
        /utf-8
    )
    if(MINIDB_WERROR)
        target_compile_options(minidb_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(minidb_warnings INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wshadow
        -Wnon-virtual-dtor
        -Woverloaded-virtual
    )
    if(MINIDB_WERROR)
        target_compile_options(minidb_warnings INTERFACE -Werror)
    endif()
    if(MINIDB_ENABLE_SANITIZERS)
        target_compile_options(minidb_warnings INTERFACE
            -fsanitize=address,undefined
            -fno-omit-frame-pointer
        )
        target_link_options(minidb_warnings INTERFACE
            -fsanitize=address,undefined
        )
    endif()
endif()

# ---------------------------------------------------------------------
#  Исходники
#
#  Проект развивается этапами, файлы появляются постепенно, поэтому
#  используется GLOB с CONFIGURE_DEPENDS: CMake сам переконфигурируется
#  при добавлении/удалении .cpp. Цели создаются только при наличии
#  исходников, чтобы конфигурация проходила на пустом дереве.
# ---------------------------------------------------------------------
file(GLOB_RECURSE MINIDB_CORE_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)
list(FILTER MINIDB_CORE_SOURCES EXCLUDE REGEX "/src/main\\.cpp$")
list(FILTER MINIDB_CORE_SOURCES EXCLUDE REGEX "/src/cli/")

# --- Ядро СУБД (библиотека) ------------------------------------------
if(MINIDB_CORE_SOURCES)
    add_library(minidb_core STATIC ${MINIDB_CORE_SOURCES})
    add_library(minidb::core ALIAS minidb_core)

    target_include_directories(minidb_core PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
    )
    target_link_libraries(minidb_core PUBLIC minidb_warnings)
    set_target_properties(minidb_core PROPERTIES
        OUTPUT_NAME "minidb_core"
        CXX_STANDARD 20
        CXX_STANDARD_REQUIRED ON
    )
endif()

# --- Консольный клиент ------------------------------------------------
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp" AND TARGET minidb_core)
    add_executable(minidb_cli
        "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp"
    )
    target_link_libraries(minidb_cli PRIVATE minidb_core)

    file(GLOB MINIDB_CLI_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/cli/*.cpp"
    )
    if(MINIDB_CLI_SOURCES)
        target_sources(minidb_cli PRIVATE ${MINIDB_CLI_SOURCES})
    endif()

    set_target_properties(minidb_cli PROPERTIES OUTPUT_NAME "minidb")
endif()

# --- Тесты -------------------------------------------------------------
if(MINIDB_BUILD_TESTS)
    enable_testing()

    file(GLOB_RECURSE MINIDB_TEST_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/*.cpp"
    )

    if(MINIDB_TEST_SOURCES AND TARGET minidb_core)
        add_executable(minidb_tests ${MINIDB_TEST_SOURCES})
        target_include_directories(minidb_tests PRIVATE
            "${CMAKE_CURRENT_SOURCE_DIR}/include"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests"
        )
        target_link_libraries(minidb_tests PRIVATE minidb_core)

        add_test(NAME minidb_tests COMMAND minidb_tests)
        set_tests_properties(minidb_tests PROPERTIES TIMEOUT 120)
    endif()
endif()

# --- Бенчмарки ---------------------------------------------------------
if(MINIDB_BUILD_BENCH)
    file(GLOB MINIDB_BENCH_SOURCES CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/bench/*.cpp"
    )
    if(MINIDB_BENCH_SOURCES AND TARGET minidb_core)
        add_executable(minidb_bench ${MINIDB_BENCH_SOURCES})
        target_link_libraries(minidb_bench PRIVATE minidb_core)
    endif()
endif()

# ---------------------------------------------------------------------
#  Итоговая сводка конфигурации
# ---------------------------------------------------------------------
list(LENGTH MINIDB_CORE_SOURCES MINIDB_CORE_SOURCES_COUNT)

message(STATUS "MiniDB ${PROJECT_VERSION}")
message(STATUS "  C++ стандарт : ${CMAKE_CXX_STANDARD}")
message(STATUS "  Компилятор   : ${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")
message(STATUS "  Тип сборки   : ${CMAKE_BUILD_TYPE}")
message(STATUS "  Тесты        : ${MINIDB_BUILD_TESTS}")
message(STATUS "  Бенчмарки    : ${MINIDB_BUILD_BENCH}")
message(STATUS "  Werror       : ${MINIDB_WERROR}")
message(STATUS "  Санитайзеры  : ${MINIDB_ENABLE_SANITIZERS}")
message(STATUS "  Исходников ядра: ${MINIDB_CORE_SOURCES_COUNT}")
