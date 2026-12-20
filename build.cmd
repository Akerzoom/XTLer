@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
pushd build
gcc -O2 -Wno-attributes -I../vt/include -c ../vt/src/*.c
if errorlevel 1 exit /b 1
set target=XLTer
set flags=
if "%1"=="test" (
 set target=check
 set flags=-DXL_TEST
)
g++ -O2 -Wall -std=c++20 %flags% -I../vt/include ../xl.cpp *.o -static -s -municode -mwindows -ldwrite -ld2d1 -lgdi32 -lcomdlg32 -o ../%target%.exe
if errorlevel 1 exit /b 1
popd
if "%1"=="test" start /wait "" check.exe

