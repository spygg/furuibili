cmake_minimum_required(VERSION 3.21)

# 版本号唯一事实来源是 src/core/version.h，这里读出来注入 project()，
# CMake 再把它传给 Android 的 versionName / versionCode，避免多处手改。
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/core/version.h" _version_header)
string(REGEX MATCH "FURUI_APP_VERSION \"([0-9]+\\.[0-9]+\\.[0-9]+)\"" _m "${_version_header}")
set(FURUI_VERSION "${CMAKE_MATCH_1}")
if(NOT FURUI_VERSION)
    message(FATAL_ERROR "无法从 src/core/version.h 解析 FURUI_APP_VERSION")
endif()

project(FuruiBilibili VERSION ${FURUI_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

message(STATUS "FuruiBilibili ${PROJECT_VERSION}")

# Android 的 versionCode 必须随发版递增，否则系统会拒绝覆盖安装（同码等于「已安装」）。
# 直接从版本号推导：major*10000 + minor*100 + patch，1.2.0 -> 10200。
math(EXPR FURUI_VERSION_CODE
     "${PROJECT_VERSION_MAJOR} * 10000 + ${PROJECT_VERSION_MINOR} * 100 + ${PROJECT_VERSION_PATCH}")
message(STATUS "Android versionCode: ${FURUI_VERSION_CODE}")

# 真实构建在 src/CMakeLists.txt；根这里只做转发，所以 `cmake -S . -B build`
# 与 `cmake -S src -B build` 都能用（同一个 build 目录不要混用两种源目录）。
add_subdirectory(src)
