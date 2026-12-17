@echo off
rem Hands the Teensy LED controller back to the DOF plugin (libdof):
rem  - restores DOF's cabinet file with the Teensy
rem  - disables TeensyFX in VPinballX.ini
rem Edit the two paths below for your setup.
setlocal
set "DOFDIR=E:\DOF\libdof\directoutputconfig"
set "VPXINI=%APPDATA%\VPinballX\10.9\VPinballX.ini"

tasklist /FI "IMAGENAME eq VPinballX.exe" | find /I "VPinballX.exe" >nul
if not errorlevel 1 (
  echo Visual Pinball is running. Close it, then run this again.
  pause
  exit /b 1
)
if not exist "%DOFDIR%\Cabinet.dof-teensy.xml" (
  echo Missing "%DOFDIR%\Cabinet.dof-teensy.xml" ^(the DOF cabinet with the Teensy^). Nothing changed.
  pause
  exit /b 1
)
copy /Y "%DOFDIR%\Cabinet.dof-teensy.xml" "%DOFDIR%\Cabinet.xml" >nul || (echo Could not restore the DOF cabinet file. & pause & exit /b 1)

powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ini = $env:VPXINI;" ^
  "$t = [IO.File]::ReadAllText($ini);" ^
  "if ($t -match '(?m)^\[Plugin\.TeensyFX\]') { $t = [regex]::Replace($t, '(?ms)(^\[Plugin\.TeensyFX\][^\[]*?^Enable\s*=\s*)\d', '${1}0'); [IO.File]::WriteAllText($ini, $t) };" ^
  "Select-String -Path $ini -Pattern '^\[Plugin\.TeensyFX\]' -Context 0,1 | ForEach-Object { 'Set: ' + $_.Line + ' / ' + $_.Context.PostContext[0] }"
echo.
echo DOF drives the LED strips again.
pause
