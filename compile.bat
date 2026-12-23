@echo off
cd /d "%~dp0"
set "BIN=C:\msys64\ucrt64\bin"
set "PATH=%BIN%;%PATH%"

echo Compiling...
g++ main.cpp -O2 -std=c++17 -o imposter.exe -lraylib
if errorlevel 1 (
    echo.
    echo Compile failed. Make sure imposter.exe is closed, then check the errors above.
    pause
    exit /b 1
)

for %%F in ("%BIN%\*raylib*.dll" "%BIN%\glfw3.dll" "%BIN%\libgcc_s_seh-1.dll" "%BIN%\libstdc++-6.dll" "%BIN%\libwinpthread-1.dll") do copy /y "%%~F" . >nul

echo Done.
if errorlevel 1 pause
