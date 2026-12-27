@echo off
rem Needs tools\ziglang (pip install --target) and tools\ffmpeg (include, lib, bin of the shared LGPL build).
setlocal
cd /d "%~dp0"
set "ZIG=..\tools\ziglang\zig.exe"
set "FF=..\tools\ffmpeg"
if not exist bin mkdir bin
"%ZIG%" c++ -target x86_64-windows-gnu -shared -O2 -Wall -Wextra -Wno-dll-attribute-on-redeclaration -fno-exceptions -fno-rtti -I%FF%\include hevcdec.cpp -L%FF%\lib -lavcodec -lavutil -lmfplat -lmfreadwrite -lmfuuid -lgdi32 -lole32 -luuid -s -o bin\hevcdec.dll || exit /b 1
"%ZIG%" c++ -target x86_64-windows-gnu -municode -O2 -Wall -Wextra wintest.cpp -lmfplat -lmfreadwrite -lmfuuid -lwindowscodecs -lshell32 -lgdi32 -ld3d11 -lole32 -luuid -s -o wintest.exe || exit /b 1
"%ZIG%" c++ -target x86_64-windows-gnu -municode -O2 -Wall -Wextra storebox.cpp -luserenv -ladvapi32 -s -o storebox.exe || exit /b 1
if exist bin\hevcdec.lib del bin\hevcdec.lib
copy /y %FF%\bin\*.dll bin\ >nul
echo built
