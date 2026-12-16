# 目标系统与处理器架构（设置 CMAKE_SYSTEM_NAME 会自动将 CMAKE_CROSSCOMPILING 置为 TRUE）
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR arm)

# 锁定 Linaro 4.9.4 绝对路径，避免不同终端下误用到系统自带的 gcc 9.4.0
set(TOOLCHAIN_ROOT "/usr/local/arm/gcc-linaro-4.9.4-2017.01-x86_64_arm-linux-gnueabihf")
set(TOOLCHAIN_PREFIX "${TOOLCHAIN_ROOT}/bin/arm-linux-gnueabihf-")

set(CMAKE_C_COMPILER   "${TOOLCHAIN_PREFIX}gcc")
set(CMAKE_CXX_COMPILER "${TOOLCHAIN_PREFIX}g++")

# 限制 CMake 查找目标库与头文件时的根目录为 ARM sysroot，防止混入宿主机 x86 库
set(CMAKE_FIND_ROOT_PATH "${TOOLCHAIN_ROOT}/arm-linux-gnueabihf/libc")

# 程序（宿主机工具）不从目标根路径找；库与头文件只从目标根路径找
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)