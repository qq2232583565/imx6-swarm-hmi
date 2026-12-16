cmake_minimum_required(VERSION 3.16)
project(imx6-swarm-hmi VERSION 0.4.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

if(CMAKE_CROSSCOMPILING)
    set(DEFAULT_MOCK OFF)
    set(DEFAULT_LVGL ON)
    set(CDDS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cyclonedds/install-arm")
else()
    set(DEFAULT_MOCK ON)
    set(DEFAULT_LVGL OFF)
    set(CDDS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cyclonedds/install-x86")
endif()

option(ENABLE_MOCK "Use x86 mock HAL instead of i.MX6ULL hardware drivers" ${DEFAULT_MOCK})
option(ENABLE_LVGL "Build LVGL 8.3.11 800x480 robot eye screen UI" ${DEFAULT_LVGL})

if(ENABLE_MOCK)
    set(HAL_SRC src/hal/hal_mock.cpp)
else()
    set(HAL_SRC src/hal/hal_imx6.cpp)
endif()

set(CDDS_HOST_IDLC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cyclonedds/install-x86/bin/idlc")
set(IDL_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${IDL_GEN_DIR}")
set(IDL_SRC "${CMAKE_CURRENT_SOURCE_DIR}/idl/SwarmMsg.idl")
set(IDL_GEN_C "${IDL_GEN_DIR}/SwarmMsg.c")
set(IDL_GEN_H "${IDL_GEN_DIR}/SwarmMsg.h")

add_custom_command(
    OUTPUT "${IDL_GEN_C}" "${IDL_GEN_H}"
    COMMAND "${CDDS_HOST_IDLC}" -l c "${IDL_SRC}"
    WORKING_DIRECTORY "${IDL_GEN_DIR}"
    DEPENDS "${IDL_SRC}"
    COMMENT "Generating CycloneDDS C types from SwarmMsg.idl"
)

# 1. 纯算法核心库
add_library(swarm_core STATIC
    src/core/swarm_fsm.cpp
    src/core/time_sync.cpp
    src/core/timeline.cpp
)
target_include_directories(swarm_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_options(swarm_core PRIVATE -Wall -Wextra -O2 -g)

# 2. 可选 LVGL 8.3.11 静态库（ARM 交叉编译默认自动开启）
set(LVGL_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/lvgl")
set(UI_SOURCES src/ui/eye_engine.cpp)
set(LVGL_ACTIVE OFF)
if(ENABLE_LVGL AND EXISTS "${LVGL_DIR}/lvgl.h")
    file(GLOB_RECURSE LVGL_C_SOURCES "${LVGL_DIR}/src/*.c")
    add_library(lvgl_embed STATIC ${LVGL_C_SOURCES})
    target_include_directories(lvgl_embed PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ui"
        "${LVGL_DIR}"
    )
    target_compile_definitions(lvgl_embed PUBLIC LV_CONF_INCLUDE_SIMPLE)
    target_compile_options(lvgl_embed PRIVATE -O2 -std=gnu99 -w)
    list(APPEND UI_SOURCES src/ui/fb_evdev_hal.cpp)
    set(LVGL_ACTIVE ON)
    message(STATUS "=== LVGL 8.3.11 Robot Eye UI: ENABLED ===")
else()
    message(STATUS "=== LVGL 8.3.11 Robot Eye UI: OFF (headless) ===")
endif()

# 3. 主节点可执行程序
add_executable(swarm_node
    src/main_node.cpp
    src/dds/dds_bus.cpp
    "${HAL_SRC}"
    ${UI_SOURCES}
    "${IDL_GEN_C}"
)
target_include_directories(swarm_node PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${IDL_GEN_DIR}"
    "${CDDS_PREFIX}/include"
)
target_compile_options(swarm_node PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -O2 -g>
    $<$<COMPILE_LANGUAGE:C>:-O2 -w>
)
target_link_libraries(swarm_node PRIVATE
    swarm_core
    "${CDDS_PREFIX}/lib/libddsc.a"
    Threads::Threads
    rt
    dl
    m
)
if(LVGL_ACTIVE)
    target_compile_definitions(swarm_node PRIVATE SWARM_HAS_LVGL=1)
    target_include_directories(swarm_node PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src/ui"
        "${LVGL_DIR}"
    )
    target_link_libraries(swarm_node PRIVATE lvgl_embed)
endif()

# 4. 宿主机单元测试
if(NOT CMAKE_CROSSCOMPILING)
    enable_testing()
    add_executable(test_swarm_core
        tests/test_swarm_core.cpp
    )
    target_link_libraries(test_swarm_core PRIVATE swarm_core)
    target_compile_options(test_swarm_core PRIVATE -Wall -Wextra -O2 -g)
    add_test(NAME swarm_core_tests COMMAND test_swarm_core)
endif()