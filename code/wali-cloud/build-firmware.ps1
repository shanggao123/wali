param([ValidateSet('main','sub')][string]$Board = 'sub')
$ErrorActionPreference='Stop'
$env:PYTHONUTF8='1'
$env:ESP_IDF_VERSION='6.1'
$env:IDF_PATH='D:\software\espressif\v6.1\esp-idf'
$env:IDF_TOOLS_PATH='D:\software\espressif\v6.1'
$env:IDF_PYTHON_ENV_PATH='D:\software\espressif\v6.1\tools\python\v6.1\venv'
$env:ESP_ROM_ELF_DIR='D:\software\espressif\v6.1\tools\esp-rom-elfs\20241011'
$env:PATH='D:\software\espressif\v6.1\tools\xtensa-esp-elf\esp-15.2.0_20251204\xtensa-esp-elf\bin;D:\software\espressif\v6.1\tools\cmake\4.0.3\bin;D:\software\espressif\v6.1\tools\ninja\1.12.1;'+$env:PATH
$project=if($Board -eq 'main'){'xiaozhi-esp32'}else{'esp32cam_round_lcd_test'}
& "$env:IDF_PYTHON_ENV_PATH\Scripts\python.exe" "$env:IDF_PATH\tools\idf.py" -C "$PSScriptRoot\..\$project" build
exit $LASTEXITCODE
