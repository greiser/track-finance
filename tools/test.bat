@echo off
rem Build and run the core test suite.
setlocal
call "%~dp0build.bat" --target ledger_tests || exit /b 1
cd /d "%~dp0.."
if "%TF_BUILD_DIR%"=="" set "TF_BUILD_DIR=build"
"%TF_BUILD_DIR%\ledger_tests.exe" %*
