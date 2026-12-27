# Notice

Required Notice: Copyright 2026 Abdullah Handal (https://github.com/Abdullah-Handal/heic-for-photos)

HEIC for Photos is licensed under the [PolyForm Noncommercial License 1.0.0](LICENSE.md). If you pass on HEIC for Photos, or anything built from its code, the "Required Notice" line above and the license must go with it.

## FFmpeg is not covered by that license

HEIC for Photos uses FFmpeg, Copyright (C) 2000-2026 the FFmpeg developers. The setup installs three FFmpeg files as they came in a ready-made package: `avcodec-63.dll`, `avutil-61.dll` and `swresample-7.dll`. FFmpeg and its use are covered by its own license, the GNU LGPL version 3 or later.

- License texts: [FFmpeg-LICENSE.txt](FFmpeg-LICENSE.txt) (LGPL version 3, and GPL version 3, which it builds on).
- Version: `n9.1-63-g97bfcd7fe3`, which means commit `97bfcd7fe3`, 63 changes after FFmpeg 9.1.
- Source code: https://github.com/FFmpeg/FFmpeg/tree/97bfcd7fe3
- Package: `ffmpeg-n9.1-63-g97bfcd7fe3-win64-lgpl-shared-9.1`, built on 2026-12-26.
- Downloaded from: https://github.com/FFmpeg-Builds/FFmpeg-Builds/releases/tag/autobuild-2026-12-26-12-40 (the build scripts are in the same project). That page removes old builds after a while, so a copy of the FFmpeg source is kept with each [release](https://github.com/Abdullah-Handal/heic-for-photos/releases) of HEIC for Photos.

Nothing in the HEIC for Photos license limits your rights to FFmpeg. For any purpose, you may modify FFmpeg, use your modified version with HEIC for Photos, and reverse engineer HEIC for Photos to debug those modifications.

### How to use your own FFmpeg

1. Build FFmpeg as shared 64-bit Windows DLLs with the HEVC decoder. The numbers must stay the same: avcodec 63, avutil 61, swresample 7.
2. Close Photos and all folder windows. Sign out of Windows and in again if a file is still in use.
3. In `%LOCALAPPDATA%\Programs\HevcDecoder`, replace the three files with yours, under the same names.

I have not tried this with another build. If it does not work, put your files into `tools\ffmpeg` and build again, see "Build it yourself" in the [README](README.md).

### Other libraries inside the FFmpeg files

The package's `avcodec-63.dll` also contains other open source libraries, for example dav1d, libvpx, LAME, Opus and OpenH264. HEIC for Photos does not call them. Each has its own license.

<details>
<summary>The options this FFmpeg was built with</summary>

```
--prefix=/ffbuild/prefix
--pkg-config-flags=--static
--pkg-config=pkg-config
--cross-prefix=x86_64-w64-mingw32-
--arch=x86_64
--target-os=mingw32
--enable-version3
--disable-debug
--enable-shared
--disable-static
--disable-w32threads
--enable-pthreads
--enable-iconv
--enable-zlib
--enable-libxml2
--enable-libzimg
--enable-libvmaf
--enable-fontconfig
--enable-libharfbuzz
--enable-libfreetype
--enable-libfribidi
--enable-lcms2
--enable-vulkan
--enable-libdav1d
--enable-libvorbis
--enable-librav1e
--enable-librsvg
--disable-libxcb
--disable-xlib
--disable-libpulse
--enable-gmp
--enable-lzma
--enable-liblcevc-dec
--enable-opencl
--enable-amf
--enable-libaom
--disable-avisynth
--enable-chromaprint
--disable-libdavs2
--disable-libdvdread
--disable-libdvdnav
--disable-libfdk-aac
--enable-ffnvcodec
--enable-cuda-llvm
--disable-frei0r
--enable-libgme
--enable-libkvazaar
--enable-libaribb24
--enable-libaribcaption
--enable-libass
--enable-libbluray
--enable-libcurl
--enable-libjxl
--enable-libmp3lame
--enable-libopus
--enable-libplacebo
--enable-librist
--enable-libssh
--enable-libtheora
--enable-libvpx
--enable-libwebp
--enable-libzmq
--enable-lv2
--enable-libvpl
--enable-openal
--enable-liboapv
--enable-libopencore-amrnb
--enable-libopencore-amrwb
--enable-libopenh264
--enable-libopenjpeg
--enable-libopenmpt
--disable-librubberband
--enable-schannel
--enable-sdl2
--enable-libsnappy
--enable-libsoxr
--enable-libsrt
--enable-libsvtav1
--enable-libtwolame
--enable-libuavs3d
--disable-libdrm
--enable-vaapi
--enable-vapoursynth
--disable-libvidstab
--enable-libvvenc
--disable-whisper
--disable-libx264
--disable-libx265
--disable-libxavs2
--disable-libxvid
--disable-libzvbi
--extra-cflags=-DLIBTWOLAME_STATIC
--extra-cxxflags=
--extra-libs=-lgomp
--extra-ldflags=-pthread
--extra-ldexeflags=
--cc=x86_64-w64-mingw32-gcc
--cxx=x86_64-w64-mingw32-g++
--ar=x86_64-w64-mingw32-gcc-ar
--ranlib=x86_64-w64-mingw32-gcc-ranlib
--nm=x86_64-w64-mingw32-gcc-nm
--extra-version=20261226
```

</details>

## Patents

HEVC is covered by patents. Nothing here gives you a license to patents that other people hold.
