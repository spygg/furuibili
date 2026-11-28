@echo off
rem ============================================================================
rem  BiliQml - Android APK build (Qt 6.11 / CMake / Ninja / NDK 27 / arm64-v8a)
rem
rem  Produces a signed, installable APK at:  bin_android\FuruiBilibili-android-arm64-v8a.apk
rem
rem  NOTE: this file is intentionally pure ASCII. cmd.exe reads .bat files in
rem  byte chunks; any non-ASCII byte can desynchronise the parser and produce
rem  random "not recognized as an internal command" errors.
rem ============================================================================
setlocal
set "ROOT=%~dp0..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "BUILD=%ROOT%\build\android"

rem ---------------------------------------------------------------- Qt kit ---
set "QTROOT="
set "QTV="
if defined QT_ROOT_DIR for %%I in ("%QT_ROOT_DIR%\..\..") do set "QTROOT=%%~fI"
if not defined QTROOT if defined QT_DIR for %%I in ("%QT_DIR%\..\..") do set "QTROOT=%%~fI"
for %%R in ("%QTROOT%" "D:\software\Qt" "E:\programes\Qt\Qt" "C:\Qt") do (
    if not defined QTV if exist "%%~R" (
        for %%V in (6.11.3 6.11.2 6.11.1 6.10.0) do (
            if not defined QTV if exist "%%~R\%%V\android_arm64_v8a\bin\qt-cmake.bat" (
                set "QTROOT=%%~R"
                set "QTV=%%V"
            )
        )
    )
)
if not defined QTV (
    echo [error] Qt for Android ^(android_arm64_v8a^) not found.
    echo         Set QT_ROOT_DIR to the Qt root that contains the 6.x version dir.
    goto :fail
)
set "QT_ANDROID=%QTROOT%\%QTV%\android_arm64_v8a"
set "QT_HOST=%QTROOT%\%QTV%\mingw_64"
if not exist "%QT_HOST%\bin\qmake.exe" set "QT_HOST=%QTROOT%\%QTV%\msvc2022_64"
echo [qt]   %QT_ANDROID%

rem ------------------------------------------------------------ Android SDK ---
set "ANDROID_SDK_ROOT="
for %%R in ("D:\software\Android\SDK" "E:\programes\Android\SDK" "%LOCALAPPDATA%\Android\Sdk" "C:\Android\Sdk") do (
    if not defined ANDROID_SDK_ROOT if exist "%%~R\platform-tools\adb.exe" set "ANDROID_SDK_ROOT=%%~R"
)
if not defined ANDROID_SDK_ROOT (
    echo [error] Android SDK not found. Set ANDROID_SDK_ROOT and retry.
    goto :fail
)
echo [sdk]  %ANDROID_SDK_ROOT%

set "ANDROID_NDK_ROOT="
for %%V in (27.2.12479018 27.1.12297006 27.0.12077973) do (
    if not defined ANDROID_NDK_ROOT if exist "%ANDROID_SDK_ROOT%\ndk\%%V\build\cmake\android.toolchain.cmake" set "ANDROID_NDK_ROOT=%ANDROID_SDK_ROOT%\ndk\%%V"
)
if not defined ANDROID_NDK_ROOT (
    for /d %%D in ("%ANDROID_SDK_ROOT%\ndk\27*") do if not defined ANDROID_NDK_ROOT set "ANDROID_NDK_ROOT=%%~fD"
)
if not defined ANDROID_NDK_ROOT (
    echo [error] Android NDK 27.x not found under %ANDROID_SDK_ROOT%\ndk
    goto :fail
)
echo [ndk]  %ANDROID_NDK_ROOT%

rem ------------------------------------------------------------------- JDK ---
if defined JAVA_HOME if exist "%JAVA_HOME%\bin\java.exe" goto :jdk_ok
set "JAVA_HOME="
for %%R in ("D:\software\Android\Studio\jbr" "C:\Program Files\Android\Android Studio\jbr") do (
    if not defined JAVA_HOME if exist "%%~R\bin\java.exe" set "JAVA_HOME=%%~R"
)
if not defined JAVA_HOME for /d %%J in ("D:\software\Android\jdk-17*" "C:\Program Files\Java\jdk-17*") do (
    if not defined JAVA_HOME set "JAVA_HOME=%%~fJ"
)
if not defined JAVA_HOME (
    echo [error] Java not found. Install the Android Studio JBR or a JDK 17+.
    goto :fail
)
:jdk_ok
echo [jdk]  %JAVA_HOME%

set "CMAKE_DIR=%QTROOT%\Tools\CMake_64\bin"
set "NINJA_DIR=%QTROOT%\Tools\Ninja"
set "PATH=%QT_HOST%\bin;%CMAKE_DIR%;%NINJA_DIR%;%JAVA_HOME%\bin;%ANDROID_SDK_ROOT%\platform-tools;%PATH%"

rem --------------------------------------------------------------- configure --
if not exist "%BUILD%" mkdir "%BUILD%"
echo.
echo [cmake] configuring
rem IMPORTANT: do NOT pass -DCMAKE_TOOLCHAIN_FILE here. qt-cmake.bat exports its own
rem CMAKE_TOOLCHAIN_FILE (qt.toolchain.cmake) which wires up the NDK, the Qt platform
rem plugins and the deployment steps. Overriding it with the raw NDK toolchain makes
rem the Ninja version probe return an empty string and the configure dies with
rem "The detected version of Ninja () is less than the version of Ninja required".
call "%QT_ANDROID%\bin\qt-cmake.bat" -S "%ROOT%" -B "%BUILD%" -G Ninja ^
    -DCMAKE_BUILD_TYPE=Release ^
    -DANDROID_ABI=arm64-v8a ^
    -DANDROID_PLATFORM=android-24 ^
    -DANDROID_SDK_ROOT="%ANDROID_SDK_ROOT%" ^
    -DANDROID_NDK_ROOT="%ANDROID_NDK_ROOT%" || goto :fail

rem ------------------------------------------------------------------- build --
echo.
echo [cmake] building APK
cmake --build "%BUILD%" --target FuruiBilibili_make_apk || goto :fail

rem Gradle daemon inherits the build pipe's stdout, so the console looks hung
rem after the APK is already produced. Stop it to release the handle.
if exist "%BUILD%\android-build\gradlew.bat" (
    echo [gradle] stopping daemon
    pushd "%BUILD%\android-build" && (call gradlew.bat --stop >nul 2>&1 & popd)
)

rem -------------------------------------------------------------------- sign --
echo.
echo [sign] zipalign + apksigner
set "BT="
for %%V in (37.0.0 36.0.0 35.0.0 34.0.0 33.0.1 31.0.0 30.0.3) do (
    if not defined BT if exist "%ANDROID_SDK_ROOT%\build-tools\%%V\apksigner.bat" set "BT=%ANDROID_SDK_ROOT%\build-tools\%%V"
)
if not defined BT (
    echo [error] build-tools with apksigner not found
    goto :fail
)

set "UNSIGNED=%BUILD%\src\android-build\build\outputs\apk\release\android-build-release-unsigned.apk"
if not exist "%UNSIGNED%" set "UNSIGNED=%BUILD%\android-build\build\outputs\apk\release\android-build-release-unsigned.apk"
if not exist "%UNSIGNED%" (
    echo [error] no Qt-produced APK found under %BUILD%\android-build\build\outputs\apk
    goto :fail
)

set "KS=%ROOT%\src\platform\android-qt6\furui-debug.keystore"
if not exist "%KS%" (
    echo [error] signing keystore missing: %KS%
    goto :fail
)
set "ALIGNED=%BUILD%\FuruiBilibili-aligned.apk"
if not exist "%ROOT%\bin_android" mkdir "%ROOT%\bin_android"
set "OUT=%ROOT%\bin_android\FuruiBilibili-android-arm64-v8a.apk"

"%BT%\zipalign.exe" -f -p 4 "%UNSIGNED%" "%ALIGNED%" || goto :fail
call "%BT%\apksigner.bat" sign --ks "%KS%" --ks-key-alias biliqml --ks-pass pass:android --key-pass pass:android --v1-signing-enabled true --v2-signing-enabled true --out "%OUT%" "%ALIGNED%" || goto :fail
call "%BT%\apksigner.bat" verify "%OUT%" || goto :fail

echo.
echo ================================================================
echo  APK ready: %OUT%
echo  install  : adb install -r "%OUT%"
echo ================================================================
goto :eof

:fail
echo.
echo Android build FAILED.
exit /b 1
