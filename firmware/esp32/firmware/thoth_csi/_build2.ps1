$env:IDF_PATH = "C:\Users\ggad\esp\esp-idf"
$env:IDF_TOOLS_PATH = "C:\Users\ggad\.espressif"
$env:IDF_PYTHON_ENV_PATH = "C:\Users\ggad\.espressif\python_env\idf5.5_py3.14_env"
Remove-Item Env:MSYSTEM -ErrorAction SilentlyContinue
Remove-Item Env:MSYS -ErrorAction SilentlyContinue
Remove-Item Env:MINGW_PREFIX -ErrorAction SilentlyContinue
$py = "C:\Users\ggad\.espressif\python_env\idf5.5_py3.14_env\Scripts\python.exe"
$tools = @(
  "C:\Users\ggad\.espressif\tools\xtensa-esp-elf",
  "C:\Users\ggad\.espressif\tools\riscv32-esp-elf",
  "C:\Users\ggad\.espressif\tools\cmake",
  "C:\Users\ggad\.espressif\tools\ninja",
  "C:\Users\ggad\.espressif\tools\esptool_py",
  "C:\Users\ggad\.espressif\tools\idf-exe",
  "C:\Users\ggad\.espressif\tools\ccache",
  "C:\Users\ggad\.espressif\tools\dfu-util",
  "C:\Users\ggad\.espressif\tools\esp-rom-elfs"
)
foreach ($t in $tools) {
  if (Test-Path $t) {
    Get-ChildItem -Recurse -Directory $t -Filter bin -ErrorAction SilentlyContinue |
      ForEach-Object { $env:PATH = "$($_.FullName);$env:PATH" }
  }
}
$env:PATH = "C:\Users\ggad\.espressif\python_env\idf5.5_py3.14_env\Scripts;$env:PATH"
Set-Location C:/Users/ggad/Desktop/thothcraft/thothESP/firmware/thoth_csi
& $py "$env:IDF_PATH\tools\idf.py" -B build_win @args
