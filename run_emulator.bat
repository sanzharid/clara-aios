@echo off
cd /d "%~dp0"
if not exist "build\clara_emulator.exe" python build.py --emulator
start "" "%~dp0build\clara_emulator.exe" "%~dp0" "%~dp0preview_books"
