@echo off
rem ============================================================
rem  Сборка MiniDB (Debug) в каталог build-mingw.
rem  Использование: scripts\build.bat [доп. флаги CMake]
rem ============================================================
setlocal

cd /d "%~dp0.."

if not exist build-mingw mkdir build-mingw

cmake -S . -B build-mingw -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug %*
if errorlevel 1 exit /b 1

cmake --build build-mingw -j
if errorlevel 1 exit /b 1

echo.
echo Сборка завершена. Бинарник: build-mingw\minidb.exe
