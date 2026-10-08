@echo off
rem Build track-finance (Release, Ninja, MSVC). Usage: tools\build.bat [cmake --build args, e.g. --target ledger_tests]
rem Works from the main checkout or any git worktree. Prebuilt vcpkg deps are reused from
rem TF_VCPKG_INSTALLED (default: C:\dev\git\track-finance\vcpkg_installed); nothing is rebuilt.
setlocal
call "%~dp0env.bat"
cd /d "%~dp0.."
if "%TF_VCPKG_INSTALLED%"=="" set "TF_VCPKG_INSTALLED=C:/dev/git/track-finance/vcpkg_installed"
if "%TF_BUILD_DIR%"=="" set "TF_BUILD_DIR=build"
if not exist "%TF_BUILD_DIR%\build.ninja" (
  cmake -S . -B "%TF_BUILD_DIR%" -G Ninja -DCMAKE_BUILD_TYPE=Release ^
    -DCMAKE_TOOLCHAIN_FILE=C:/vcpkg/scripts/buildsystems/vcpkg.cmake ^
    -DVCPKG_TARGET_TRIPLET=x64-windows ^
    -DTF_VCPKG_INSTALLED="%TF_VCPKG_INSTALLED%" || exit /b 1
)
cmake --build "%TF_BUILD_DIR%" %* || exit /b 1
