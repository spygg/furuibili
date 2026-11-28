#pragma once

// 版本号唯一事实来源。根 CMakeLists.txt 在 configure 阶段读取这里注入
// project(... VERSION ...)，CMake 再把版本同步给 Android 的 versionName。
// 发版时只改这一处 + src/version.json（见 README「在线更新」）。
#define FURUI_APP_VERSION "1.1.0"
#define FURUI_APP_NAME "福瑞哔哩哔哩"
