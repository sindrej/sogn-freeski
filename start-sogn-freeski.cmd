@echo off
setlocal
chcp 65001 >nul
title Sogn Freeski
set "BASE=https://github.com/sindrej/sogn-freeski/releases/latest/download"
set "DIR=%LOCALAPPDATA%\Sogn Freeski"
set "GAME=%DIR%\sogn-freeski.exe"
set "NEW=%DIR%\sogn-freeski.new.exe"
if not exist "%DIR%" mkdir "%DIR%"

echo Ser etter ny versjon ...
curl -fsSL --max-time 20 -o "%DIR%\newest.txt" "%BASE%/version.txt" || goto play
if not exist "%GAME%" goto fetch
fc /b "%DIR%\newest.txt" "%DIR%\installed.txt" >nul 2>&1 && goto play

:fetch
echo Hentar nyaste versjon ...
curl -fL --max-time 600 -o "%NEW%" "%BASE%/sogn-freeski.exe" || goto play
set /p WANTED=<"%DIR%\newest.txt"
certutil -hashfile "%NEW%" SHA256 | findstr /i /x "%WANTED%" >nul || goto play
move /y "%NEW%" "%GAME%" >nul || goto play
copy /y "%DIR%\newest.txt" "%DIR%\installed.txt" >nul

:play
if not exist "%GAME%" (
  echo Fekk ikkje henta spelet. Sjekk nettet og prøv igjen.
  pause
  exit /b 1
)
start "" "%GAME%"
