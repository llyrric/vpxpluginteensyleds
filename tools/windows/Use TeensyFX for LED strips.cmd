@echo off
rem Hands the Teensy LED controller from the DOF plugin (libdof) to the TeensyFX plugin:
rem  - DOF gets a cabinet file without the Teensy (LedWiz devices stay on DOF)
rem  - TeensyFX is enabled in VPinballX.ini
rem Run "Use DOF for LED strips.cmd" to switch back. Edit the two paths below for your setup.
setlocal
set "DOFDIR=E:\DOF\libdof\directoutputconfig"
set "VPXINI=%APPDATA%\VPinballX\10.9\VPinballX.ini"

tasklist /FI "IMAGENAME eq VPinballX.exe" | find /I "VPinballX.exe" >nul
if not errorlevel 1 (
  echo Visual Pinball is running. Close it, then run this again.
  pause
  exit /b 1
)
if not exist "%DOFDIR%\Cabinet.no-teensy.xml" (
  echo Missing "%DOFDIR%\Cabinet.no-teensy.xml". Nothing changed.
  pause
  exit /b 1
)
rem Keep the original DOF cabinet (with the Teensy) the first time
if not exist "%DOFDIR%\Cabinet.dof-teensy.xml" copy /Y "%DOFDIR%\Cabinet.xml" "%DOFDIR%\Cabinet.dof-teensy.xml" >nul
copy /Y "%DOFDIR%\Cabinet.no-teensy.xml" "%DOFDIR%\Cabinet.xml" >nul || (echo Could not update the DOF cabinet file. & pause & exit /b 1)

powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$ini = $env:VPXINI;" ^
  "Copy-Item $ini ($ini + '.before-teensyfx.bak') -Force;" ^
  "$t = [IO.File]::ReadAllText($ini);" ^
  "if ($t -match '(?m)^\[Plugin\.TeensyFX\]') { $t = [regex]::Replace($t, '(?ms)(^\[Plugin\.TeensyFX\][^\[]*?^Enable\s*=\s*)\d', '${1}1') } else { $t = $t.TrimEnd() + \"`r`n`r`n[Plugin.TeensyFX]`r`nEnable = 1`r`n\" };" ^
  "[IO.File]::WriteAllText($ini, $t);" ^
  "Select-String -Path $ini -Pattern '^\[Plugin\.TeensyFX\]' -Context 0,1 | ForEach-Object { 'Set: ' + $_.Line + ' / ' + $_.Context.PostContext[0] }"
echo.
echo TeensyFX now drives the LED strips. DOF keeps the LedWiz devices.
pause
