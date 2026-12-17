@echo off
REM Builds Proton's Windows zlib binaries from the bundled source in
REM shared\util\zlib and copies them to where the app projects expect them.
REM
REM   x64  zlibwapi.dll + zlibwapi.lib   zlib + minizip, exported by the
REM                                      ordinals in zlibwapi.def (next to
REM                                      this script)
REM   x86  zlib1.dll + zdll.lib          zlib only, the standard zlib1.dll
REM                                      (exports from zlib's win32\zlib.def)
REM
REM Both use the static C runtime (/MT) like the apps do, so neither DLL
REM needs a Visual C++ redistributable. /Brepro keeps the output identical
REM from run to run with the same compiler.
REM
REM Usage: BuildZlibDlls.bat [nopause] [nocopy]
REM   nocopy   build into this folder's build\ only, copy nothing
REM
REM Needs Visual Studio with the C++ x64/x86 tools. Run it after replacing
REM shared\util\zlib with a newer zlib, then rebuild and test the apps.
REM See shared\util\zlib\PROTON_README.txt.

setlocal EnableExtensions
REM (taken before the argument loop: a plain "shift" would move %%0 too)
set "HERE=%~dp0"
set "NOPAUSE="
set "NOCOPY="
:parse_args
if "%~1"=="" goto args_done
if /I "%~1"=="nopause" set "NOPAUSE=1"
if /I "%~1"=="nocopy" set "NOCOPY=1"
shift /1
goto parse_args
:args_done
if defined NO_PAUSE set "NOPAUSE=1"

if not exist "%HERE%zlibwapi.def" goto err_layout
for %%I in ("%HERE%..\..\util\zlib") do set "ZLIB=%%~fI"
for %%I in ("%HERE%..") do set "SHAREDWIN=%%~fI"
for %%I in ("%HERE%..\..\..") do set "PROTON=%%~fI"
if not exist "%ZLIB%\zlib.h" goto err_layout
if not exist "%ZLIB%\contrib\minizip\unzip.c" goto err_layout
if not exist "%SHAREDWIN%\lib\64" goto err_layout
if not exist "%PROTON%\shared\win\zlib\zlibwapi.def" goto err_layout

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto err_vs
set "VSDIR="
for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%I"
if not defined VSDIR goto err_vs
set "VCVARS=%VSDIR%\VC\Auxiliary\Build\vcvarsall.bat"
if not exist "%VCVARS%" goto err_vs

set "OUT64=%HERE%build\x64"
set "OUT86=%HERE%build\x86"
if not exist "%OUT64%" mkdir "%OUT64%"
if not exist "%OUT86%" mkdir "%OUT86%"
if not exist "%OUT64%" goto err_build
if not exist "%OUT86%" goto err_build

set ZSRC="%ZLIB%\adler32.c" "%ZLIB%\compress.c" "%ZLIB%\crc32.c" "%ZLIB%\deflate.c" "%ZLIB%\gzclose.c" "%ZLIB%\gzlib.c" "%ZLIB%\gzread.c" "%ZLIB%\gzwrite.c" "%ZLIB%\infback.c" "%ZLIB%\inffast.c" "%ZLIB%\inflate.c" "%ZLIB%\inftrees.c" "%ZLIB%\trees.c" "%ZLIB%\uncompr.c" "%ZLIB%\zutil.c"
set MZSRC="%ZLIB%\contrib\minizip\ioapi.c" "%ZLIB%\contrib\minizip\iowin32.c" "%ZLIB%\contrib\minizip\unzip.c" "%ZLIB%\contrib\minizip\zip.c"
set CFLAGS=/nologo /c /O2 /MT /W3 /Brepro /DNDEBUG /DWIN32 /D_CRT_SECURE_NO_DEPRECATE /D_CRT_NONSTDC_NO_DEPRECATE /I"%ZLIB%"

echo === x64 zlibwapi.dll
call :build_x64
if errorlevel 1 goto err_build
echo === x86 zlib1.dll
call :build_x86
if errorlevel 1 goto err_build

if defined NOCOPY goto done

echo === copying
copy /Y "%OUT64%\zlibwapi.dll" "%SHAREDWIN%\lib\64\zlibwapi.dll" >nul
if errorlevel 1 goto err_copy
copy /Y "%OUT64%\zlibwapi.lib" "%SHAREDWIN%\lib\64\zlibwapi.lib" >nul
if errorlevel 1 goto err_copy
copy /Y "%OUT86%\zlib1.dll" "%SHAREDWIN%\lib\zlib1.dll" >nul
if errorlevel 1 goto err_copy
copy /Y "%OUT86%\zdll.lib" "%SHAREDWIN%\lib\zdll.lib" >nul
if errorlevel 1 goto err_copy
copy /Y "%OUT86%\zlib1.dll" "%SHAREDWIN%\utils\zlib1.dll" >nul
if errorlevel 1 goto err_copy
REM the Windows projects take zlib.h from shared\win\include: keep it the
REM header these DLLs were built from
copy /Y "%ZLIB%\zlib.h" "%SHAREDWIN%\include\zlib.h" >nul
if errorlevel 1 goto err_copy
copy /Y "%ZLIB%\zconf.h" "%SHAREDWIN%\include\zconf.h" >nul
if errorlevel 1 goto err_copy

REM app bin folders that already hold a copy get the new one (a folder that
REM has none is left alone). Other apps: copy the DLL from shared\win\lib.
for %%A in (ArduboySim RTBareBones RTLooneyLadders RTPack RTShader RTSimpleApp RTDink) do call :copy_app "%%A"
if defined COPY_FAILED goto err_copy

:done
echo.
echo Done. Built in %HERE%build
if not defined NOPAUSE pause
exit /b 0

:build_x64
setlocal
call "%VCVARS%" x64 >nul
if errorlevel 1 exit /b 1
cl %CFLAGS% /DZLIB_WINAPI /I"%ZLIB%\contrib\minizip" /Fo"%OUT64%\\" %ZSRC% %MZSRC%
if errorlevel 1 exit /b 1
rc /nologo /dWIN32 /I"%ZLIB%" /fo"%OUT64%\zlibwapi.res" "%ZLIB%\contrib\zlib1-dll\zlibwapi.rc"
if errorlevel 1 exit /b 1
link /nologo /DLL /Brepro /OPT:REF /OPT:ICF /DEF:"%HERE%zlibwapi.def" /IMPLIB:"%OUT64%\zlibwapi.lib" /OUT:"%OUT64%\zlibwapi.dll" "%OUT64%\adler32.obj" "%OUT64%\compress.obj" "%OUT64%\crc32.obj" "%OUT64%\deflate.obj" "%OUT64%\gzclose.obj" "%OUT64%\gzlib.obj" "%OUT64%\gzread.obj" "%OUT64%\gzwrite.obj" "%OUT64%\infback.obj" "%OUT64%\inffast.obj" "%OUT64%\inflate.obj" "%OUT64%\inftrees.obj" "%OUT64%\trees.obj" "%OUT64%\uncompr.obj" "%OUT64%\zutil.obj" "%OUT64%\ioapi.obj" "%OUT64%\iowin32.obj" "%OUT64%\unzip.obj" "%OUT64%\zip.obj" "%OUT64%\zlibwapi.res"
if errorlevel 1 exit /b 1
exit /b 0

:build_x86
setlocal
call "%VCVARS%" x86 >nul
if errorlevel 1 exit /b 1
cl %CFLAGS% /Oy- /Fo"%OUT86%\\" %ZSRC%
if errorlevel 1 exit /b 1
rc /nologo /dWIN32 /fo"%OUT86%\zlib1.res" "%ZLIB%\win32\zlib1.rc"
if errorlevel 1 exit /b 1
link /nologo /DLL /Brepro /OPT:REF /OPT:ICF /DEF:"%ZLIB%\win32\zlib.def" /IMPLIB:"%OUT86%\zdll.lib" /OUT:"%OUT86%\zlib1.dll" "%OUT86%\adler32.obj" "%OUT86%\compress.obj" "%OUT86%\crc32.obj" "%OUT86%\deflate.obj" "%OUT86%\gzclose.obj" "%OUT86%\gzlib.obj" "%OUT86%\gzread.obj" "%OUT86%\gzwrite.obj" "%OUT86%\infback.obj" "%OUT86%\inffast.obj" "%OUT86%\inflate.obj" "%OUT86%\inftrees.obj" "%OUT86%\trees.obj" "%OUT86%\uncompr.obj" "%OUT86%\zutil.obj" "%OUT86%\zlib1.res"
if errorlevel 1 exit /b 1
exit /b 0

:copy_app
if exist "%PROTON%\%~1\bin\zlibwapi.dll" copy /Y "%OUT64%\zlibwapi.dll" "%PROTON%\%~1\bin\zlibwapi.dll" >nul
if errorlevel 1 set "COPY_FAILED=1"
if exist "%PROTON%\%~1\bin\zlib1.dll" copy /Y "%OUT86%\zlib1.dll" "%PROTON%\%~1\bin\zlib1.dll" >nul
if errorlevel 1 set "COPY_FAILED=1"
exit /b 0

:err_layout
echo ERROR: this script must sit in proton\shared\win\zlib, next to zlibwapi.def, with zlib in shared\util\zlib.
goto fail
:err_vs
echo ERROR: Visual Studio with the C++ tools was not found (vswhere).
goto fail
:err_build
echo ERROR: the build failed, nothing was copied.
goto fail
:err_copy
echo ERROR: a copy failed. Is one of the DLLs in use by a running app?
goto fail
:fail
if not defined NOPAUSE pause
exit /b 1
