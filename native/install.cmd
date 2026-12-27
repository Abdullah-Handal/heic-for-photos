@echo off
rem Adds the HEVC decoder for this Windows user only. No administrator rights, no Microsoft file is changed.
setlocal
set "ID=5B1E7A60-6A0C-4B0E-9B55-2D0C6E4B7F11"
set "ID2=5B1E7A61-6A0C-4B0E-9B55-2D0C6E4B7F11"
set "TAIL=00001000800000AA00389B71"
set "DIR=%LOCALAPPDATA%\Programs\HevcDecoder"
set "C=HKCU\Software\Classes"
set "T=%C%\MediaFoundation\Transforms"
if not exist "%~dp0bin\hevcdec.dll" echo Build it first: build.cmd& exit /b 1
set "P={43564548-0000-0010-8000-00AA00389B71}"
for /f "tokens=3" %%v in ('reg query "%T%\Preferred" /v "%P%" 2^>nul ^| findstr REG_SZ') do if /i not "%%v"=="{%ID%}" echo Another HEVC decoder is chosen already: %%v. Nothing was changed.& exit /b 1
set "MOV=%C%\.mov\ShellEx\{e357fccd-a995-4576-b01f-234630154e96}"
for /f "tokens=3" %%v in ('reg query "%MOV%" /ve 2^>nul ^| findstr /r "REG_SZ.*{"') do if /i not "%%v"=="{%ID2%}" echo Another program draws the .mov previews already: %%v. Nothing was changed.& exit /b 1
rem A decoder in use (Photos, folder previews) cannot be overwritten, but it can be renamed; programs already open keep the old one.
del "%DIR%\*.old" 2>nul
if exist "%DIR%\hevcdec.dll" ren "%DIR%\hevcdec.dll" "hevcdec-%RANDOM%.old"
rem robocopy leaves files alone that are the same already
robocopy "%~dp0bin" "%DIR%" *.dll /r:0 /np /njh /njs /ndl /nfl >nul
if errorlevel 8 echo A file is in use. Close Photos and all folder windows, wait a minute, try again.& exit /b 1
copy /y "%~dp0uninstall.cmd" "%DIR%\" >nul
rem Store apps (Movies & TV) are locked in and may read only what is open to all of them. Needed, but not enough for Movies & TV (2026-12-27)
icacls "%DIR%" /grant *S-1-15-2-1:(OI)(CI)(RX) >nul || exit /b 1
reg add "%C%\CLSID\{%ID%}" /ve /d "HEVC decoder (FFmpeg)" /f >nul || exit /b 1
reg add "%C%\CLSID\{%ID%}\InprocServer32" /ve /d "%DIR%\hevcdec.dll" /f >nul || exit /b 1
reg add "%C%\CLSID\{%ID%}\InprocServer32" /v ThreadingModel /d Both /f >nul || exit /b 1
reg add "%T%\%ID%" /ve /d "HEVC decoder (FFmpeg)" /f >nul || exit /b 1
reg add "%T%\%ID%" /v MFTFlags /t REG_DWORD /d 1 /f >nul || exit /b 1
rem video/HEVC in, video/NV12 and video/P010 out
reg add "%T%\%ID%" /v InputTypes /t REG_BINARY /d 76696473%TAIL%48455643%TAIL% /f >nul || exit /b 1
reg add "%T%\%ID%" /v OutputTypes /t REG_BINARY /d 76696473%TAIL%4E563132%TAIL%76696473%TAIL%50303130%TAIL% /f >nul || exit /b 1
reg add "%T%\Categories\d6c02d4b-6833-45b4-971a-05a4b04bab91\%ID%" /f >nul || exit /b 1
rem Microsoft's HEIF decoder takes only decoders on this list
reg add "%T%\Preferred" /v "%P%" /d "{%ID%}" /f >nul || exit /b 1
rem folder previews of .mov
reg add "%C%\CLSID\{%ID2%}" /ve /d ".mov previews (HEVC decoder)" /f >nul || exit /b 1
reg add "%C%\CLSID\{%ID2%}\InprocServer32" /ve /d "%DIR%\hevcdec.dll" /f >nul || exit /b 1
reg add "%C%\CLSID\{%ID2%}\InprocServer32" /v ThreadingModel /d Both /f >nul || exit /b 1
reg add "%MOV%" /ve /d "{%ID2%}" /f >nul || exit /b 1
echo HEVC decoder installed for this user. If Photos is open, close it once.
