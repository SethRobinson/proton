zlib in Proton
==============

This folder is zlib 1.4 (November 2026), unmodified, taken from the official
release:

  https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.gz
  SHA-256 02dd159783677a749c04adbdd02b55b8a2bcc7e054f51b76b549199a916ad584
  (the same hash is published on https://zlib.net/)

It replaced zlib 1.2.3 in December 2026. Only part of the release is kept:

  *.c *.h, ChangeLog, FAQ, INDEX, LICENSE, README, zlib.3   the library
  doc/algorithm.txt
  win32/zlib.def, zlib1.rc, DLL_FAQ.txt, README-WIN32.txt    for zlib1.dll
  contrib/minizip/ (sources only)                            for zlibwapi.dll
  contrib/zlib1-dll/zlibwapi.rc, readme.txt

Two files here are Proton's, not zlib's: this one, and gzio.c, an empty
placeholder for old build lists (zlib moved its gz* functions out of gzio.c
in 1.2.4; see the comment in that file).

Do not edit the zlib files. To quiet a warning, use a pragma or a compiler
flag in the build that includes them.


Who uses it
-----------

- HTML5 builds compile the .c files (the ZLIB_SRC line of each app's
  html5\build_release.bat).
- Linux builds use the system zlib unless an app calls
  proton_use_internal_zlib() in shared/linux/Proton.cmake.
- Windows apps link a DLL built from this folder: zlibwapi.dll (x64) or
  zlib1.dll (Win32 configurations, and the prebuilt x86 RTPack.exe in
  shared\win\utils). The DLLs, their import libraries and a copy of
  zlib.h/zconf.h live under shared\win (lib\64, lib, utils, include), and
  each app keeps a copy of the DLL in its bin folder.
- macOS, iOS and Android link the zlib of the platform.

contrib/minizip is only compiled into zlibwapi.dll, which has always exported
the unz*/zip* functions. The engine itself still uses its own older copy in
shared/util/unzip (MiniZip 1.01h with Proton additions in unzip.c).


Upgrading zlib
--------------

1. Download the new release and check its SHA-256 against zlib.net.
2. Replace the files listed above with the new ones. If zlib added or removed
   a .c file, update the source lists: html5\build_release.bat of every app,
   shared/linux/Proton.cmake, shared/psp2/Proton.cmake and
   shared\win\zlib\BuildZlibDlls.bat.
3. If win32/zlib.def gained functions, add them at the END of
   shared\win\zlib\zlibwapi.def with new ordinals. Never renumber: exes
   import zlibwapi.dll by ordinal.
4. Run shared\win\zlib\BuildZlibDlls.bat. It builds both DLLs and copies
   them, the import libraries and the headers into place (close any running
   app first, a DLL in use can't be replaced).
5. Rebuild and test: tests\harness.ps1 on Windows and html5, and RTDink's
   script\TestAll.bat. Fonts and textures are zlib-packed, so a broken zlib
   shows up at once.
6. Update the version and hash at the top of this file.
