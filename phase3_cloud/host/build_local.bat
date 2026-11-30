@echo off
rem build_local.bat - Windows build of the CPU-only Phase 3 host targets.
rem
rem   build_local.bat            builds build\selfcheck.exe and build\emul.exe
rem   build\selfcheck.exe --artifacts C:\GitRepos\PCAMCNN\artifacts
rem   build\emul.exe      --artifacts C:\GitRepos\PCAMCNN\artifacts --tiles 1024
rem
rem The XRT host (pcam_host.cpp) is not built here: there is no XRT on this
rem machine. Build it on the OCT VM with `make host`.
rem
rem Compiler: the MinGW g++ 8.3.0 that ships with Vitis HLS 2023.2 (the
rem same compiler csim and phase2_hls\scripts\build_native.bat use), by
rem full path. Flags match the HLS csim build of tb_top.cpp: -std=c++14 -O2.

setlocal

set "HERE=%~dp0"
set "REPO=%HERE%..\.."
set "ART=%REPO%\artifacts"
set "HLS_SRC=%REPO%\phase2_hls\src"
set "HLS_INC=C:\Xilinx\Vitis_HLS\2023.2\include"
set "MINGW_BIN=C:\Xilinx\Vitis_HLS\2023.2\tps\mingw\8.3.0\win64.o\nt\bin"
set "OUTDIR=%HERE%build"

if not exist "%MINGW_BIN%\g++.exe" (
    echo ERROR: no g++ at %MINGW_BIN%
    exit /b 1
)
if not exist "%OUTDIR%" mkdir "%OUTDIR%"
set "PATH=%MINGW_BIN%;%PATH%"
echo Compiler: %MINGW_BIN%\g++.exe

rem -static: no runtime dependency on the MinGW libstdc++/libgcc DLLs.
rem emul drops -Wall: the ap_int headers and kernel loop labels are noisy.
g++ -std=c++14 -O2 -Wall -static ^
    -I"%ART%\weights" ^
    "%HERE%selfcheck.cpp" -o "%OUTDIR%\selfcheck.exe"
if errorlevel 1 (
    echo BUILD FAILED: selfcheck
    exit /b 1
)
echo Built %OUTDIR%\selfcheck.exe

g++ -std=c++14 -O2 -static -DPCAM_EMUL ^
    -I"%HLS_SRC%" -I"%ART%\weights" -I"%HLS_INC%" ^
    "%HERE%selfcheck.cpp" "%HLS_SRC%\pcam_infer.cpp" -o "%OUTDIR%\emul.exe"
if errorlevel 1 (
    echo BUILD FAILED: emul
    exit /b 1
)
echo Built %OUTDIR%\emul.exe

endlocal
