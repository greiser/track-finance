@echo off
call "%~dp0env.bat"
cd /d "%~dp0.."
C:\vcpkg\vcpkg.exe install --triplet x64-windows --x-install-root=vcpkg_installed
