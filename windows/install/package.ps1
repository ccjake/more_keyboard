# Makes the Windows release package: a zip with the program, the dictionaries
# and the double-click install scripts.
param(
  [Parameter(Mandatory)][string]$BinFolder,  # contains more_keyboard.dll and mk_server.exe
  [Parameter(Mandatory)][string]$Zip
)
$ErrorActionPreference = 'Stop'
$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$stage = Join-Path ([IO.Path]::GetTempPath()) ("mk_package_" + [Guid]::NewGuid())
New-Item -ItemType Directory (Join-Path $stage 'more_keyboard\dict') | Out-Null
try {
  $dir = Join-Path $stage 'more_keyboard'
  foreach ($f in 'more_keyboard.dll', 'mk_server.exe') { Copy-Item -LiteralPath (Join-Path $BinFolder $f) $dir }
  foreach ($f in 'pinyin.tsv', 'german.tsv', 'english.tsv', 'bigram.tsv', 'README.md') { Copy-Item -LiteralPath (Join-Path $repo "data\dict\$f") (Join-Path $dir 'dict') }
  foreach ($f in 'install.cmd', 'install.ps1', 'uninstall.cmd', 'uninstall.ps1', 'README.txt') { Copy-Item -LiteralPath (Join-Path $PSScriptRoot $f) $dir }
  Copy-Item -LiteralPath (Join-Path $repo 'LICENSE') (Join-Path $dir 'LICENSE.txt')
  if (Test-Path -LiteralPath $Zip) { Remove-Item -LiteralPath $Zip }
  Compress-Archive -Path $dir -DestinationPath $Zip
} finally {
  Remove-Item -LiteralPath $stage -Recurse -Force
}
