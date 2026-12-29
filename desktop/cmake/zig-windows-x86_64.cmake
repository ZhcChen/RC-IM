# 在 macOS 本机用 zig 交叉编译 Windows x64（MinGW ABI）。
# 用法：cmake -S desktop -B desktop/build-win64 -DCMAKE_TOOLCHAIN_FILE=desktop/cmake/zig-windows-x86_64.cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(_zig "${CMAKE_CURRENT_LIST_DIR}/../tools/zig")
set(CMAKE_C_COMPILER "${_zig}/x86_64-windows-cc")
set(CMAKE_AR "${_zig}/zig-ar" CACHE FILEPATH "")
set(CMAKE_RANLIB "${_zig}/zig-ranlib" CACHE FILEPATH "")
set(CMAKE_RC_COMPILER "${_zig}/x86_64-windows-rc" CACHE FILEPATH "")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
