$ErrorActionPreference = "Stop"
. C:/Users/ggad/esp/esp-idf/export.ps1 | Out-Null
Set-Location C:/Users/ggad/Desktop/thothcraft/thothESP/firmware/thoth_csi
idf.py -B build_win build 2>&1 | Select-Object -Last 14
