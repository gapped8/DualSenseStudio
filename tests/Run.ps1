$ErrorActionPreference = 'Stop'
$compiler = Get-Command x86_64-w64-mingw32-clang++.exe -ErrorAction SilentlyContinue
if (!$compiler -and (Test-Path -LiteralPath "$PSScriptRoot\..\toolchain.local")) { $compiler = Join-Path (Get-Content -LiteralPath "$PSScriptRoot\..\toolchain.local" -TotalCount 1).Trim() 'x86_64-w64-mingw32-clang++.exe' }
if (!$compiler) { throw 'llvm-mingw non trovato: aggiungi la sua cartella bin al PATH.' }
$out = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString()+'.exe')
Push-Location $PSScriptRoot
try {
    & $compiler -std=c++20 -DUNICODE -D_UNICODE -static InputReplay.cpp CalibrationReplay.cpp ../cpp-preview/Roster.cpp ../cpp-preview/Advanced.cpp ../cpp-preview/Controllers.cpp ../cpp-preview/Connection.cpp ../cpp-preview/Lighting.cpp ../cpp-preview/PadArt.cpp -o $out -lsetupapi -lcfgmgr32 -lbthprops -ltaskschd -loleaut32 -luuid -lbcrypt -ldwmapi -lhid -lgdiplus -lgdi32 -lcomdlg32 -lole32 -lshell32 -ladvapi32
    if ($LASTEXITCODE) { throw 'Compilazione test fallita' }
    & $out
    if ($LASTEXITCODE) { throw 'Test fallito' }
} finally {
    Pop-Location
    if (Test-Path -LiteralPath $out) { Remove-Item -LiteralPath $out }
}

