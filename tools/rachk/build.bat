@echo off
rem tools/rachk: the PC check's build (README.md), 32-bit like the MCU, with Visual Studio 2022's cl.
rem Into out\rachk\ (gitignored): rcheevos and the module's helpers as Firm_MCU/build_ra.sh builds
rem them, then e2e.exe (e2e.c includes Firm_MCU/RA/ra.c, Firm_Saturn/ra_runs.h and sh2run.c) and
rem pcrun.exe (the module's load alone, for capacity.py) lean.exe (the leaner engine's sizes, lean.c), lfuzz.exe (the
rem compact engine against rcheevos on random achievements, lfuzz.c) and leanc.exe (the sets'
rem compiler for the card, leanc.c).
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" >nul 2>nul
set HERE=%~dp0
set RA=%HERE%..\..\Firm_MCU\RA
set OUT=%HERE%..\..\out\rachk
set DEFS=/D RC_NO_THREADS /D RC_STATIC /D NDEBUG /D LEAN_COMPILER /D RA_COMPILER /D malloc=ra_malloc /D calloc=ra_calloc /D realloc=ra_realloc /D free=ra_free /D strtoul=ra_strtoul
set INC=/I %HERE%pcinc /I %RA% /I %RA%\include /I %RA%\rcheevos
if not exist %OUT%\obj mkdir %OUT%\obj
cl /nologo /O2 /MT /W0 /c %DEFS% %INC% /Fo%OUT%\obj\ %RA%\rcheevos\*.c %RA%\rc_compat.c %RA%\rc_util.c %RA%\rhash\md5.c %RA%\lean.c >%OUT%\build.log || (type %OUT%\build.log & exit /b 1)
rem (C4005: ra_hook.h and RA/ra.h define some of the same numbers)
cl /nologo /O2 /MT /W3 /wd4996 /wd4005 /c /D RC_NO_THREADS /D RC_STATIC /D NDEBUG /D LEAN_COMPILER /D RA_COMPILER %INC% /Fo%OUT%\e2e.obj %HERE%e2e.c || exit /b 1
link /nologo /STACK:1048576 /OUT:%OUT%\e2e.exe %OUT%\e2e.obj %OUT%\obj\*.obj || exit /b 1
echo built out\rachk\e2e.exe
cl /nologo /O2 /MT /W3 /wd4996 /c /D RC_NO_THREADS /D RC_STATIC /D NDEBUG /D LEAN_COMPILER /D RA_COMPILER %INC% /Fo%OUT%\pcrun.obj %HERE%pcrun.c || exit /b 1
link /nologo /STACK:1048576 /OUT:%OUT%\pcrun.exe %OUT%\pcrun.obj %OUT%\obj\*.obj || exit /b 1
echo built out\rachk\pcrun.exe
cl /nologo /O2 /MT /W3 /wd4996 /c /D RC_NO_THREADS /D RC_STATIC /D NDEBUG /D LEAN_COMPILER /D RA_COMPILER %INC% /Fo%OUT%\lean.obj %HERE%lean.c || exit /b 1
link /nologo /STACK:1048576 /OUT:%OUT%\lean.exe %OUT%\lean.obj %OUT%\obj\*.obj || exit /b 1
echo built out\rachk\lean.exe
cl /nologo /O2 /MT /W3 /wd4996 /c /D RC_NO_THREADS /D RC_STATIC /D NDEBUG /D LEAN_COMPILER /D RA_COMPILER %INC% /Fo%OUT%\lfuzz.obj %HERE%lfuzz.c || exit /b 1
link /nologo /STACK:1048576 /OUT:%OUT%\lfuzz.exe %OUT%\lfuzz.obj %OUT%\obj\*.obj || exit /b 1
echo built out\rachk\lfuzz.exe
cl /nologo /O2 /MT /W3 /wd4996 /wd4005 /c /D RC_NO_THREADS /D RC_STATIC /D NDEBUG /D LEAN_COMPILER /D RA_COMPILER %INC% /Fo%OUT%\leanc.obj %HERE%leanc.c || exit /b 1
link /nologo /STACK:1048576 /OUT:%OUT%\leanc.exe %OUT%\leanc.obj %OUT%\obj\*.obj || exit /b 1
echo built out\rachk\leanc.exe
