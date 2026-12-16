cmake_minimum_required(VERSION 3.16)
project(imx6-swarm-hmi VERSION 0.2.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 99)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

set(CDDS_HOST_IDLC "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cyclonedds/install-x86/bin/idlc")
if(CMAKE_CROSSCOMPILING)
    set(CDDS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cyclonedds/install-arm")
else()
    set(CDDS_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/third_party/cyclonedds/install-x86")
endif()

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

# 1. 纯算法核心库（零 DDS/硬件依赖，便于宿主 CTest 与 Valgrind 完整单测）
add_library(swarm_core STATIC
    src/core/swarm_fsm.cpp
    src/core/time_sync.cpp
)
target_include_directories(swarm_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_compile_options(swarm_core PRIVATE -Wall -Wextra -O2 -g)

# 2. 主节点可执行程序（x86 虚拟节点 + ARM 开发板共用源码）
add_executable(swarm_node
    src/main_node.cpp
    src/dds/dds_bus.cpp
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

# 3. 宿主机单元测试（仅非交叉编译时启用）
if(NOT CMAKE_CROSSCOMPILING)
    enable_testing()
    add_executable(test_swarm_core
        tests/test_swarm_core.cpp
    )
    target_link_libraries(test_swarm_core PRIVATE swarm_core)
    target_compile_options(test_swarm_core PRIVATE -Wall -Wextra -O2 -g)
    add_test(NAME swarm_core_tests COMMAND test_swarm_core)
endif()