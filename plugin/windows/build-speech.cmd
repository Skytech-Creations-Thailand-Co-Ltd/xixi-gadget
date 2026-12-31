@echo off
setlocal
if "%~1"=="" exit /b 2
set "CSC=%SystemRoot%\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
if not exist "%CSC%" (echo Install .NET Framework 4.x on 64-bit Windows. & exit /b 1)
set "SPEECH="
for /d %%D in ("%SystemRoot%\Microsoft.NET\assembly\GAC_MSIL\System.Speech\v4.0_*") do if exist "%%D\System.Speech.dll" set "SPEECH=%%D\System.Speech.dll"
if not defined SPEECH (echo System.Speech not found. & exit /b 1)
"%CSC%" /nologo /optimize+ /target:exe /reference:"%SPEECH%" /out:"%~f1" "%~dp0Speech.cs"
exit /b %errorlevel%
