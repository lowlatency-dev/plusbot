cmake_minimum_required(VERSION 3.16)
project(plusbot CXX)

# === C++20, агрессивные оптимизации ===
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# -O3 + native + быстрая математика, -pipe через RAM
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -mtune=native -pipe -fno-plt -ffunction-sections -fdata-sections")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE "-Wl,--gc-sections -Wl,--as-needed")

# === Пути ===
set(TDLIB_ROOT /opt/build/td)
set(TDLIB_BUILD ${TDLIB_ROOT}/build)
set(TDLIB_INCLUDE ${TDLIB_ROOT}/td)

include_directories(
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/src
    ${TDLIB_ROOT}
    ${TDLIB_BUILD}
)

# === Исходники бота ===
set(SOURCES
    src/main.cpp
    src/tg_client.cpp
    src/sum_parser.cpp
    src/filter.cpp
    src/config.cpp
    src/web_server.cpp
)

add_executable(plusbot ${SOURCES})

# === Линковка с TDLib (libtdjson), SQLite, pthread, jemalloc ===
target_link_libraries(plusbot PRIVATE
    ${TDLIB_BUILD}/libtdjson.so
    sqlite3
    jemalloc
    pthread
    ssl
    crypto
    z
    dl
)

# rpath чтобы бинарь находил libtdjson.so при запуске
set_target_properties(plusbot PROPERTIES
    INSTALL_RPATH "${TDLIB_BUILD}"
    BUILD_RPATH "${TDLIB_BUILD}"
    BUILD_WITH_INSTALL_RPATH TRUE
)

# Многопоточная компиляция
set_target_properties(plusbot PROPERTIES UNITY_BUILD OFF)

message(STATUS "plusbot: C++ flags  = ${CMAKE_CXX_FLAGS_RELEASE}")
message(STATUS "plusbot: TDLib root = ${TDLIB_ROOT}")
