@echo off
rem ============================================================
rem  Запуск веб-интерфейса MiniDB (Ctrl+C — остановить).
rem  Использование: scripts\serve.bat [порт] [файл-БД]
rem  Примеры:
rem     scripts\serve.bat
rem     scripts\serve.bat 9000 data\shop.mdb
rem ============================================================
setlocal
cd /d "%~dp0.."

if not exist build-mingw\minidb.exe (
    echo Сначала соберите проект: scripts\build.bat
    exit /b 1
)

set PORT=%~1
if "%PORT%"=="" set PORT=8080

set DB=%~2
if "%DB%"=="" set DB=data\web.mdb

set CREATE=
if not exist "%DB%" set CREATE=--create

echo Веб-интерфейс MiniDB: http://127.0.0.1:%PORT%
echo Остановка: Ctrl+C
echo.
build-mingw\minidb.exe --serve --port %PORT% %CREATE% %DB%
