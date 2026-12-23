@echo off
rem Double click: opens the launcher, or shows the open one. Builds only the first time.
cd /d "%~dp0"
cargo xtask launcher --no-game || pause
