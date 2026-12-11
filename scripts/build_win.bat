@echo off
REM Configure + build yynet on Windows with MSVC 2022 and Ninja.
REM Usage: scripts\build_win.bat [build-dir]
setlocal

set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
set "CMAKE=C:\App\Qt\Tools\CMake_64\bin\cmake.exe"
set "NINJA=C:\App\Qt\Tools\Ninja"
set "SRC=%~dp0.."
if "%BUILD_DIR%"=="" set "BUILD_DIR=%SRC%\build-win"

call "%VCVARS%" >nul || exit /b 1
set "PATH=%NINJA%;%PATH%"

cmake -S "%SRC%" -B "%BUILD_DIR%" -G Ninja ^
  -DCMAKE_BUILD_TYPE=Debug ^
  -DCMAKE_MAKE_PROGRAM="%NINJA%\ninja.exe" ^
  -DBUILD_DEMO=ON ^
  -DBUILD_TESTS=ON
if errorlevel 1 exit /b 1

cmake --build "%BUILD_DIR%" --parallel
if errorlevel 1 exit /b 1

echo Build OK: %BUILD_DIR%
endlocal
