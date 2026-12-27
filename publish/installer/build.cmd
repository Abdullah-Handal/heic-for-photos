@echo off
rem Needs tools\inno (Inno Setup 7, portable) and native\bin (made by native\build.cmd).
"%~dp0..\..\tools\inno\ISCC.exe" /Qp "%~dp0setup.iss"
