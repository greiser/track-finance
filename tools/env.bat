@echo off
rem Developer environment: MSVC x64 + bundled CMake/Ninja + vcpkg root.
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
call "C:\dev\tools\VisualStudio\community\VC\Auxiliary\Build\vcvars64.bat" >nul
set "PATH=C:\dev\tools\VisualStudio\community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;C:\dev\tools\VisualStudio\community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
set "VCPKG_ROOT=C:\vcpkg"
