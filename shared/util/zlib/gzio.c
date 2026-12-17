/* gzio.c -- NOT part of zlib. A Proton placeholder, see PROTON_README.txt.

   zlib 1.2.3 kept its gz* file functions in gzio.c. Since 1.2.4 they live in
   gzlib.c, gzread.c, gzwrite.c and gzclose.c. Older app build lists (html5
   build_release.bat files, flash and WebOS makefiles) still name gzio.c, so
   this empty file keeps them compiling. Nothing in Proton calls the gz*
   functions; a build that needs them should list the four files above
   instead of this one. */

typedef int proton_gzio_placeholder;
