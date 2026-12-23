@echo off
rem Double click: builds the engine if needed and opens the launcher.
cd /d "%~dp0"
cargo xtask launcher --no-game || pause
