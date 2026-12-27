@echo off
rem Takes the HEVC decoder out again. Photos and videos are not touched.
setlocal
set "ID=5B1E7A60-6A0C-4B0E-9B55-2D0C6E4B7F11"
set "ID2=5B1E7A61-6A0C-4B0E-9B55-2D0C6E4B7F11"
set "C=HKCU\Software\Classes"
set "T=%C%\MediaFoundation\Transforms"
reg query "%T%\Preferred" /v "{43564548-0000-0010-8000-00AA00389B71}" 2>nul | findstr /i "%ID%" >nul && reg delete "%T%\Preferred" /v "{43564548-0000-0010-8000-00AA00389B71}" /f >nul
reg delete "%T%\Categories\d6c02d4b-6833-45b4-971a-05a4b04bab91\%ID%" /f >nul 2>nul
reg delete "%T%\%ID%" /f >nul 2>nul
reg delete "%C%\CLSID\{%ID%}" /f >nul 2>nul
set "MOV=%C%\.mov\ShellEx\{e357fccd-a995-4576-b01f-234630154e96}"
reg query "%MOV%" /ve 2>nul | findstr /i "%ID2%" >nul && reg delete "%MOV%" /f >nul
reg delete "%C%\CLSID\{%ID2%}" /f >nul 2>nul
echo HEVC decoder removed. You can delete the folder %LOCALAPPDATA%\Programs\HevcDecoder
