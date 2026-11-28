@echo off
rem ============================================================================
rem  FuruiBilibili - Windows desktop build (Qt 6 / MinGW / CMake / Ninja)
rem
rem  Output: bin_qt6\FuruiBilibili.exe plus everything windeployqt deploys
rem          (Qt DLLs, QML modules, multimedia plugin). Double-click to run.
rem
rem  Pure ASCII on purpose: cmd.exe parses .bat in byte chunks and non-ASCII
rem  bytes can desynchronise the parser.
rem ============================================================================
setlocal
set "ROOT=%~dp0..\.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "BUILD=%ROOT%\build\windows"
set "DIST=%ROOT%\bin_qt6"

rem ---------------------------------------------------------------- Qt kit ---
set "QTROOT="
set "QTV="
if defined QT_ROOT_DIR for %%I in ("%QT_ROOT_DIR%\..\..") do set "QTROOT=%%~fI"
for %%R in ("%QTROOT%" "D:\software\Qt" "E:\programes\Qt\Qt" "C:\Qt") do (
    if not defined QTV if exist "%%~R" (
        for %%V in (6.11.3 6.11.2 6.11.1 6.10.0 6.9.0 6.8.3) do (
            if not defined QTV if exist "%%~R\%%V\mingw_64\bin\qmake.exe" (
                set "QTROOT=%%~R"
                set "QTV=%%V"
            )
        )
    )
)
if not defined QTV (
    echo [error] Qt for Windows ^(mingw_64^) not found. Set QT_ROOT_DIR and retry.
    goto :fail
)
set "QT=%QTROOT%\%QTV%\mingw_64"
echo [qt]  %QT%

set "CMAKE_DIR=%QTROOT%\Tools\CMake_64\bin"
set "NINJA_DIR=%QTROOT%\Tools\Ninja"
set "MINGW_DIR=%QTROOT%\Tools\mingw1310_64\bin"
if not exist "%MINGW_DIR%\g++.exe" set "MINGW_DIR=%QTROOT%\Tools\mingw1310_64\bin"
set "PATH=%QT%\bin;%MINGW_DIR%;%CMAKE_DIR%;%NINJA_DIR%;%PATH%"

rem --------------------------------------------------------------- configure --
if not exist "%BUILD%" mkdir "%BUILD%"
echo.
echo [cmake] configuring
cmake -S "%ROOT%" -B "%BUILD%" -G Ninja ^
    -DCMAKE_BUILD_TYPE=Release ^
    -DCMAKE_PREFIX_PATH="%QT%" ^
    -DCMAKE_C_COMPILER="%MINGW_DIR%\gcc.exe" ^
    -DCMAKE_CXX_COMPILER="%MINGW_DIR%\g++.exe" || goto :fail

echo.
echo [cmake] building
cmake --build "%BUILD%" --parallel || goto :fail

rem ----------------------------------------------------------------- deploy --
if not exist "%DIST%" mkdir "%DIST%"
copy /y "%BUILD%\FuruiBilibili.exe" "%DIST%\" >nul || goto :fail

echo.
echo [windeployqt] deploying Qt runtime + QML modules
windeployqt --no-translations --qmldir "%ROOT%\src\ui\qml" "%DIST%\FuruiBilibili.exe" || goto :fail

echo.
echo ================================================================
echo  Desktop build ready: %DIST%\FuruiBilibili.exe
echo ================================================================
goto :eof

:fail
echo.
echo Windows build FAILED.
exit /b 1
