@echo off
rem Builds tera-focusfix with Visual Studio 2019/2022:
rem   build\x86\dinput8.dll         32-bit P31 client
rem   build\x86-focus\dinput8.dll   32-bit, alt-tab fix only (P33/Akeron)
rem   build\x64\dinput8.dll         64-bit v115 client
rem   build\x64-winmm\winmm.dll     64-bit, alt-tab fix only, for clients with their own dinput8.dll (P100 Phoenix)
rem plus the helper tools in build\<arch>\tools\
rem Usage: build.cmd [x86 ^| x86-focus ^| x64 ^| x64-winmm]   (no argument = everything)
setlocal
cd /d "%~dp0"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo Visual Studio with C++ tools not found & exit /b 1)

if "%~1"=="" (set "WANT=x86 x86-focus x64 x64-winmm") else (set "WANT=%~1")
for %%t in (%WANT%) do (
  if "%%t"=="x86"       (call :build x86 x86 || exit /b 1)
  if "%%t"=="x86-focus" (call :focus || exit /b 1)
  if "%%t"=="x64"       (call :build amd64 x64 || exit /b 1)
  if "%%t"=="x64-winmm" (call :winmm || exit /b 1)
)
echo BUILD OK
exit /b 0

:focus
setlocal
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul 2>nul || exit /b 1
set "OUT=build\x86-focus"
if not exist %OUT%\obj mkdir %OUT%\obj
echo [x86-focus] dinput8.dll
cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /DFOCUS_ONLY /EHsc /LD /Fo%OUT%\obj\ src\dllmain.cpp src\dinput_cache.cpp src\log.cpp src\mem.cpp ^
   /Fe:%OUT%\dinput8.dll /link /DEF:src\dinput8.def user32.lib >%OUT%\obj\dll.log || (type %OUT%\obj\dll.log & exit /b 1)
findstr /i /c:"warning" %OUT%\obj\dll.log
del /q %OUT%\*.exp %OUT%\*.lib 2>nul
exit /b 0

:winmm
setlocal
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" amd64 >nul 2>nul || exit /b 1
set "OUT=build\x64-winmm"
if not exist %OUT%\obj mkdir %OUT%\obj
if not exist %OUT%\test mkdir %OUT%\test
echo [x64-winmm] winmm.dll
ml64 /nologo /c /Fo%OUT%\obj\winmm_stubs.obj src\winmm_stubs.asm >%OUT%\obj\asm.log || (type %OUT%\obj\asm.log & exit /b 1)
rc /nologo /fo %OUT%\obj\winmm.res src\winmm.rc || exit /b 1
cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /DFOCUS_ONLY /DPROXY_WINMM /EHsc /LD /Fo%OUT%\obj\ src\dllmain.cpp src\winmm_proxy.cpp src\dinput_cache.cpp src\log.cpp src\mem.cpp ^
   /Fe:%OUT%\winmm.dll /link /DEF:src\winmm.def %OUT%\obj\winmm_stubs.obj %OUT%\obj\winmm.res user32.lib >%OUT%\obj\dll.log || (type %OUT%\obj\dll.log & exit /b 1)
findstr /i /c:"warning" %OUT%\obj\dll.log
echo [x64-winmm] test
cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /LD /DSTANDIN /Fo%OUT%\obj\standin.obj tools\winmmtest\winmmtest.c /Fe:%OUT%\test\dinput8.dll /link /EXPORT:DirectInput8Create >nul || exit /b 1
cl /nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /Fo%OUT%\obj\ tools\winmmtest\winmmtest.c /Fe:%OUT%\test\winmmtest.exe >nul || exit /b 1
del /q %OUT%\*.exp %OUT%\*.lib %OUT%\test\*.exp %OUT%\test\*.lib 2>nul
exit /b 0

:build
setlocal
call "%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat" %1 >nul 2>nul || exit /b 1
set "OUT=build\%2"
if not exist %OUT%\obj mkdir %OUT%\obj
if not exist %OUT%\tools mkdir %OUT%\tools
set CFLAGS=/nologo /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS
echo [%2] dinput8.dll
cl %CFLAGS% /EHsc /LD /Fo%OUT%\obj\ src\dllmain.cpp src\dinput_cache.cpp src\client_x86.cpp src\renderkick.cpp src\statefilter.cpp src\uicache.cpp src\recorder.cpp src\gc_interval.cpp src\perf.cpp src\log.cpp src\mem.cpp ^
   /Fe:%OUT%\dinput8.dll /link /DEF:src\dinput8.def user32.lib >%OUT%\obj\dll.log || (type %OUT%\obj\dll.log & exit /b 1)
findstr /i /c:"warning" %OUT%\obj\dll.log
echo [%2] tools
cl %CFLAGS% /Fo%OUT%\obj\ tools\inject\inject.c       /Fe:%OUT%\tools\inject.exe    >nul || exit /b 1
cl %CFLAGS% /Fo%OUT%\obj\ tools\proxytest\proxytest.c /Fe:%OUT%\tools\proxytest.exe >nul || exit /b 1
cl %CFLAGS% /Fo%OUT%\obj\ tools\devtime\devtime.c     /Fe:%OUT%\tools\devtime.exe   >nul || exit /b 1
if "%2"=="x86" (
  cl %CFLAGS% /Fo%OUT%\obj\ tools\sampler\tsampler.c    /Fe:%OUT%\tools\tsampler.exe >nul || exit /b 1
  cl %CFLAGS% /LD /Fo%OUT%\obj\ tools\diag\diag.c       /Fe:%OUT%\tools\diag.dll     >nul || exit /b 1
  cl %CFLAGS% /LD /Fo%OUT%\obj\ tools\d3dcount\d3dcount.c /Fe:%OUT%\tools\d3dcount.dll user32.lib >nul || exit /b 1
  cl %CFLAGS% /Fo%OUT%\obj\ tools\d3dcount\d3dhost.c    /Fe:%OUT%\tools\d3dhost.exe  >nul || exit /b 1
  cl %CFLAGS% /Fo%OUT%\obj\ tools\d3dcount\uihost.c     /Fe:%OUT%\tools\uihost.exe   >nul || exit /b 1
  cl %CFLAGS% /LD /Fo%OUT%\obj\ tools\uiprobe\uiprobe.c  /Fe:%OUT%\tools\uiprobe.dll  user32.lib >nul || exit /b 1
  cl %CFLAGS% /LD /Fo%OUT%\obj\ tools\uiskip\uiskip.c    /Fe:%OUT%\tools\uiskip.dll   user32.lib >nul || exit /b 1
)
del /q %OUT%\*.exp %OUT%\*.lib %OUT%\tools\*.exp %OUT%\tools\*.lib 2>nul
exit /b 0
