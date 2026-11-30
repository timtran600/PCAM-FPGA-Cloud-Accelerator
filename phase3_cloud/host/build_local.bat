@echo off
rem build_local.bat - Windows build of the CPU-side Phase 3 host targets.
rem
rem   build_local.bat            builds build\selfcheck.exe and build\host_cpu.exe
rem   build\selfcheck.exe --artifacts C:\GitRepos\PCAMCNN\artifacts
rem   build\host_cpu.exe  --artifacts C:\GitRepos\PCAMCNN\artifacts --n-tiles 1024
rem
rem host_cpu is host.cpp linked with run_kernel_cpu.cpp (the kernel is
rem phase2_hls\src\pcam_infer.cpp called as a C++ function). The XRT build
rem (host.cpp + run_kernel_xrt.cpp) is not built here: there is no XRT on
rem this machine. Build it on the OCT VM with `make host`.
rem
rem Compiler: the MinGW g++ 8.3.0 that ships with Vitis HLS 2023.2 (the
rem same compiler csim and phase2_hls\scripts\build_native.bat use), by
rem full path. Flags match the HLS csim build of tb_top.cpp: -std=c++14 -O2.
rem Outputs go to phase3_cloud\host\build\ only.

setlocal

set "HERE=%~dp0"
set "REPO=%HERE%..\.."
set "ART=%REPO%\artifacts"
set "HLS_SRC=%REPO%\phase2_hls\src"
set "TB_DIR=%REPO%\phase2_hls\tb"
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
rem selfcheck includes pcam_infer.hpp for the kernel's layout macros, so
rem it needs ap_int.h too; -isystem keeps -Wall quiet about the vendor
rem headers without hiding warnings in our own code. host_cpu drops
rem -Wall: the kernel source's loop labels are noisy.
g++ -std=c++14 -O2 -Wall -static ^
    -I"%TB_DIR%" -I"%ART%\weights" -I"%HLS_SRC%" -isystem "%HLS_INC%" ^
    "%HERE%selfcheck.cpp" -o "%OUTDIR%\selfcheck.exe"
if errorlevel 1 (
    echo BUILD FAILED: selfcheck
    exit /b 1
)
echo Built %OUTDIR%\selfcheck.exe

g++ -std=c++14 -O2 -static ^
    -I"%TB_DIR%" -I"%ART%\weights" -I"%HLS_SRC%" -I"%HLS_INC%" ^
    "%HERE%host.cpp" "%HERE%run_kernel_cpu.cpp" "%HLS_SRC%\pcam_infer.cpp" ^
    -o "%OUTDIR%\host_cpu.exe"
if errorlevel 1 (
    echo BUILD FAILED: host_cpu
    exit /b 1
)
echo Built %OUTDIR%\host_cpu.exe

endlocal
