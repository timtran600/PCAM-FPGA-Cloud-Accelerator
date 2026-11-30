@echo off
rem build_native_csim.bat - native build of the whole-network testbench with
rem the compiler vitis-run csim itself uses in Vitis HLS 2023.2: MSYS2 g++
rem 6.2.0 (posix threads) in <Vitis_HLS>\tps\win64\msys64\mingw64\bin, as
rem named by AP_GCC_PATH in the generated csim/build/csim.mk.
rem
rem Needed from DSE run 13 on: the streamed kernel includes hls_stream.h,
rem which uses std::mutex / std::this_thread and does not compile with the
rem win32-thread MinGW g++ 8.3.0 that build_native.bat uses.
rem
rem Flags follow the csim compile line (csim.mk): -std=c++14 -O2 -DNDEBUG.
rem
rem   build_native_csim.bat
rem   build\tb_native_csim.exe [n_tiles] [artifacts_dir] [first_tile]
rem   run_full_split.ps1 -Exe build\tb_native_csim.exe ...

setlocal
set "HERE=%~dp0"
set "SRC=%HERE%..\src"
set "TB=%HERE%..\tb"
set "ART=%HERE%..\..\artifacts"
set "HLS_INC=C:\Xilinx\Vitis_HLS\2023.2\include"
set "GCC_BIN=C:\Xilinx\Vitis_HLS\2023.2\tps\win64\msys64\mingw64\bin"
set "OUTDIR=%HERE%build"

if not exist "%OUTDIR%" mkdir "%OUTDIR%"
if not exist "%GCC_BIN%\g++.exe" (
    echo ERROR: no g++ at %GCC_BIN%
    exit /b 1
)
set "PATH=%GCC_BIN%;%PATH%"
echo Compiler: %GCC_BIN%\g++.exe
g++ --version | findstr /b "g++"
g++ -O2 -std=c++14 -DNDEBUG -static ^
    -I"%HLS_INC%" -I"%SRC%" -I"%ART%\weights" ^
    "%SRC%\pcam_infer.cpp" "%TB%\tb_top.cpp" ^
    -o "%OUTDIR%\tb_native_csim.exe"
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
echo Built %OUTDIR%\tb_native_csim.exe
endlocal
