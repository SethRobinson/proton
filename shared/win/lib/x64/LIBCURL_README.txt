libcurl for the Windows x64 builds
==================================

What is here (updated December 18, 2026):

  libcurl-x64.dll      libcurl 8.24.0, the official curl-for-win build 8.24.0_1
                       (built December 9, 2026)
  libcurl.dll.a        its import library. MSVC's linker takes it as it is:
                       list it in AdditionalDependencies like a .lib
  curl-ca-bundle.crt   the Mozilla CA bundle from curl.se, dated December 3,
                       2026 (113 certificates)
  LICENSE.libcurl.txt  the license texts of libcurl and of everything linked
                       into the DLL. Ship it next to the DLL.
  ..\..\include\curl   the 8.24.0 headers

Source:
  https://curl.se/windows/dl-8.24.0_1/curl-8.24.0_1-win64-mingw.zip
  SHA-256 12ebcfb9d525207a0857bebbaa06e7d5864cce0c862ea8b26aaa58ee70698d4a
  https://curl.se/ca/cacert-2026-12-03.pem
  SHA-256 e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12

The DLL is one file. These are linked into it: LibreSSL 4.4.1 (TLS),
nghttp2 1.71.0, nghttp3 1.19.0, ngtcp2 1.26.0, libssh2 1.11.1, brotli 1.2.1,
zstd 1.6.0, zlib-ng 2.3.3, libpsl 0.23.3. It imports only Windows' own DLLs
and the Universal CRT (part of Windows 10 and 11).

What it replaced: libcurl 7.67.0 (2019), which needed libssl-1_1-x64.dll and
libcrypto-1_1-x64.dll (OpenSSL 1.1.1b) next to it, and a static libcurl.a
that nothing linked. An app no longer ships the two OpenSSL DLLs: take them
out of its bin folder, its package scripts and its installer's file list
(and have the installer delete the copies an older install left).

An app ships: libcurl-x64.dll, curl-ca-bundle.crt and LICENSE.libcurl.txt
next to its exe. The CA bundle is not built into the DLL: the engine code
(Network/NetHTTP_libCURL.cpp, Network/NetHTTPCurl.cpp) passes the file name
with CURLOPT_CAINFO, relative to the working directory.

Mixing old and new works both ways, because the exe imports the functions by
name: an exe linked against the old import library runs with the new DLL, and
the other way round, as long as the code only uses what libcurl 7.67 had.

The DLL is signed by curl-for-win's own certificate, which Windows does not
know: Explorer and Get-AuthenticodeSignature show the signature as not
trusted. That is how curl.se ships it. Check the zip's SHA-256 instead.

How to update
-------------

1. https://curl.se/windows/ lists the current build with its SHA-256. Get
   the "64-bit" (win64-mingw) zip and check the hash.
2. From the zip: bin\libcurl-x64.dll and lib\libcurl.dll.a go here,
   include\curl\*.h go to shared\win\include\curl. Leave the other headers
   and the static .a files of the zip alone (they are for MinGW builds).
3. The zip has no CA bundle. Get cacert.pem from
   https://curl.se/docs/caextract.html, check its SHA-256 (the .sha256 file
   beside it) and save it here as curl-ca-bundle.crt.
4. Rebuild LICENSE.libcurl.txt from the zip's COPYING.txt and the license
   file of each folder under dep\ (the list of libraries can change).
   A copy keeps the zip's file dates, which are older than the last build's
   object files, so MSBuild sees nothing new and neither recompiles nor
   relinks. Set the copied files' modified time to now (PowerShell:
   (Get-Item file).LastWriteTime = Get-Date) or rebuild the app.
5. If the zip's DLL imports something new (dumpbin /dependents), say so here.
6. Copy the DLL, the bundle and the license file into the bin folder of each
   app that uses libcurl (they are not tracked there), rebuild it and run
   something that downloads over https. RTDink: build Release GL x64, then
   RTDink\script\TestAll.bat (its autotest installs DMODs from the network).
7. Update the version numbers and hashes in this file.
