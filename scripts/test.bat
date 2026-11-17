@echo off
rem ============================================================
rem  Сборка и запуск всех тестов MiniDB.
rem  Использование: scripts\test.bat
rem ============================================================
setlocal

cd /d "%~dp0.."

call "%~dp0build.bat"
if errorlevel 1 exit /b 1

ctest --test-dir build-mingw --output-on-failure
if errorlevel 1 exit /b 1

echo.
echo Все тесты пройдены.
