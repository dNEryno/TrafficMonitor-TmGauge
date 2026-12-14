@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
if errorlevel 1 (echo VCVARS_FAIL & exit /b 1)
cd /d C:\36\tmp\TrafficMonitor\TmGauge
cl /nologo /LD /std:c++17 /EHsc /O2 /MT /utf-8 /DUNICODE /D_UNICODE TmGauge.cpp /link /OUT:TmGauge.dll /SUBSYSTEM:WINDOWS gdiplus.lib user32.lib gdi32.lib user32.lib
echo EXITCODE=%errorlevel%
if exist TmGauge.dll (dir TmGauge.dll | findstr TmGauge.dll)

