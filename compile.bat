@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0"

if not exist "main.cpp" (
    echo ERROR: main.cpp was not found beside this script.
    goto :failed
)

rem Set MSYS2_ROOT before running to use a custom MSYS2 installation.
if not defined MSYS2_ROOT set "MSYS2_ROOT=%SystemDrive%\msys64"
if exist "%MSYS2_ROOT%\usr\bin\bash.exe" goto :check_tools
if exist "%LOCALAPPDATA%\Programs\msys64\usr\bin\bash.exe" (
    set "MSYS2_ROOT=%LOCALAPPDATA%\Programs\msys64"
    goto :check_tools
)

echo MSYS2 was not found. Installing it...
where winget >nul 2>&1
if errorlevel 1 goto :install_direct
winget install --id MSYS2.MSYS2 --exact --silent --accept-package-agreements --accept-source-agreements
if exist "%MSYS2_ROOT%\usr\bin\bash.exe" goto :check_tools
if exist "%SystemDrive%\msys64\usr\bin\bash.exe" (
    set "MSYS2_ROOT=%SystemDrive%\msys64"
    goto :check_tools
)

:install_direct
rem Fall back to the official MSYS2 installer in the user's local folder.
set "MSYS2_ROOT=%LOCALAPPDATA%\Programs\msys64"
powershell -NoProfile -Command "$ErrorActionPreference='Stop'; $r=Invoke-RestMethod 'https://api.github.com/repos/msys2/msys2-installer/releases/latest'; $a=$r.assets | Where-Object { $_.name -match '^msys2-x86_64-[0-9]+\.exe$' } | Select-Object -First 1; if (!$a) { throw 'MSYS2 installer not found in latest release' }; $f=Join-Path $env:TEMP $a.name; Invoke-WebRequest -UseBasicParsing -Uri $a.browser_download_url -OutFile $f; if ($a.digest -and $a.digest.StartsWith('sha256:')) { $hash=(Get-FileHash $f -Algorithm SHA256).Hash; if ($hash -ne $a.digest.Substring(7)) { throw 'Installer checksum mismatch' } }; $p=Start-Process -FilePath $f -ArgumentList @('install','--confirm-command','--root',([string][char]34 + $env:MSYS2_ROOT + [string][char]34)) -Wait -PassThru; if ($p.ExitCode -ne 0) { throw ('Installer exited with code ' + $p.ExitCode) }; Remove-Item -LiteralPath $f -Force"
if errorlevel 1 goto :failed
if not exist "%MSYS2_ROOT%\usr\bin\bash.exe" (
    echo ERROR: MSYS2 installation was not found at "%MSYS2_ROOT%".
    goto :failed
)

:check_tools
set "BIN=%MSYS2_ROOT%\ucrt64\bin"
set "PATH=%BIN%;%PATH%"
if not exist "%BIN%\g++.exe" goto :install_tools
if not exist "%MSYS2_ROOT%\ucrt64\include\raylib.h" goto :install_tools
if not exist "%MSYS2_ROOT%\ucrt64\lib\libraylib.dll.a" goto :install_tools
if not exist "%BIN%\libraylib.dll" goto :install_tools
for %%D in (libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll) do if not exist "%BIN%\%%D" goto :install_tools
goto :build

:install_tools
echo Installing the UCRT64 compiler and raylib...
set "MSYSTEM=UCRT64"
set "CHERE_INVOKING=1"
rem MSYS2 requires a full update before installing packages. A core update
rem may close the first shell, so start a fresh one for the second pass.
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "pacman -Syu --noconfirm"
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "pacman -Syu --noconfirm"
if errorlevel 1 goto :failed
"%MSYS2_ROOT%\usr\bin\bash.exe" -lc "pacman -S --needed --noconfirm mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-raylib"
if errorlevel 1 goto :failed
if not exist "%BIN%\g++.exe" goto :failed
if not exist "%BIN%\libraylib.dll" goto :failed

:build
echo Compiling imposter.exe...
"%BIN%\g++.exe" main.cpp -O2 -std=c++17 -o imposter-build.exe -lraylib
if errorlevel 1 goto :failed
move /y imposter-build.exe imposter.exe >nul
if errorlevel 1 (
    echo ERROR: Could not replace imposter.exe. Close it and try again.
    goto :failed
)

rem Copy runtime libraries, skipping identical files so a running copy
rem does not unnecessarily lock them during a rebuild.
for %%D in (libraylib.dll libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll) do (
    call :copy_runtime "%%D"
    if errorlevel 1 goto :failed
)
if exist "%BIN%\glfw3.dll" (
    call :copy_runtime "glfw3.dll"
    if errorlevel 1 goto :failed
)
echo Build complete. Run imposter.exe.
exit /b 0

:copy_runtime
if not exist "%BIN%\%~1" (
    echo ERROR: Missing runtime library "%BIN%\%~1".
    exit /b 1
)
if exist "%~1" (
    fc /b "%BIN%\%~1" "%~1" >nul 2>&1
    if not errorlevel 1 exit /b 0
)
copy /y "%BIN%\%~1" "%~1" >nul
exit /b %errorlevel%

:failed
echo.
echo Build setup failed. Check the messages above and your internet connection.
if /i not "%~1"=="--no-pause" pause
exit /b 1
