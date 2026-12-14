@echo off
rem Opens the asset editor (fve --editor) from the Windows build.
rem Double-click this file, or drop a picture, .glb mesh or model on it to open that.
set EXE=%~dp0build\windows-release\Release\fve.exe
if not exist "%EXE%" (
    echo The engine is not built yet: run update-engine.bat first.
    pause
    exit /b 1
)
cd /d "%~dp0build\windows-release\Release"
if "%~1"=="" (
    start "" "%EXE%" --editor
) else (
    start "" "%EXE%" --edit "%~1"
)
