@echo off
REM Flash thoth-rpi5.img to the attached USB drive (PhysicalDrive1 = SanDisk 57GB).
REM Must run elevated: right-click -> Run as administrator.
setlocal
set IMG=%~dp0thoth-rpi-1.3.15.img
set DEV=\\.\PhysicalDrive1

if not exist "%IMG%" (
  echo ERROR: %IMG% not found — wait for the build to finish.
  exit /b 1
)

echo About to write %IMG% to %DEV% (all data on it will be erased).
choice /c YN /m "Proceed"
if errorlevel 2 exit /b 1

echo Writing image (this takes a few minutes)...
"C:\Program Files\Git\usr\bin\dd.exe" if="%IMG%" of="%DEV%" bs=4M --progress
if errorlevel 1 (
  echo dd failed — make sure this window is elevated and the drive is not in use.
  exit /b 1
)
sync
echo.
echo Done. The bootfs partition should appear as a removable drive.
echo Safely eject the USB drive, then plug it into the Pi 5 and power on.
echo On first boot the thoth daemon is already installed and running.
echo If it has no WiFi it advertises the provisioning beacon over BLE —
echo send WiFi creds from the phone app (Rooms flow), then it joins your network.
echo Dashboard: http://thoth-^<name^>.local (name assigned on first boot)
