param([string]$ToolchainBin)
$ErrorActionPreference = 'Stop'
if (!$ToolchainBin) {
    $compiler = Get-Command x86_64-w64-mingw32-clang++.exe -ErrorAction SilentlyContinue
    if ($compiler) { $ToolchainBin = Split-Path $compiler.Source }
    elseif (Test-Path -LiteralPath "$PSScriptRoot\toolchain.local") { $ToolchainBin = (Get-Content -LiteralPath "$PSScriptRoot\toolchain.local" -TotalCount 1).Trim() }
    else { throw 'llvm-mingw non trovato: aggiungi la sua cartella bin al PATH o usa -ToolchainBin.' }
}
$compiler = Join-Path $ToolchainBin 'x86_64-w64-mingw32-clang++.exe'
$windres = Join-Path $ToolchainBin 'x86_64-w64-mingw32-windres.exe'
$resource = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString() + '.o')
$output = Join-Path $PSScriptRoot 'DualSenseStudio.exe'
Push-Location (Join-Path $PSScriptRoot 'cpp-preview')
try {
    # Le foto dei controller non sono nel repository: senza, l'app usa il disegno vettoriale.
    $options = @()
    if (Test-Path -LiteralPath 'art\00.png') { $options += '-DCON_FOTO' }
    & $windres @options Studio.rc -o $resource
    if ($LASTEXITCODE) { throw 'Compilazione delle risorse non riuscita.' }
    $sources = (Get-ChildItem -File -Filter '*.cpp').FullName
    & $compiler -std=c++20 -O2 -s -static -municode -mwindows -DUNICODE -D_UNICODE $sources $resource -o $output -lhid -lsetupapi -lcfgmgr32 -lbthprops -ltaskschd -lole32 -loleaut32 -luuid -lshell32 -lcomdlg32 -ldwmapi -lgdiplus -lgdi32 -ladvapi32 -lbcrypt
    if ($LASTEXITCODE) { throw 'Compilazione di DualSenseStudio.exe non riuscita.' }
} finally {
    Pop-Location
    if (Test-Path -LiteralPath $resource) { Remove-Item -LiteralPath $resource }
}
