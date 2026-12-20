# Installs the input method for all users. Run as administrator.
# Changes: files in "C:\Program Files\more_keyboard" and the registration done
# by more_keyboard.dll. uninstall.ps1 reverts both.
param([Parameter(Mandatory)][string]$BuildFolder)
$ErrorActionPreference = 'Stop'

$identity = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Please run this script as administrator.'
}

$repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
$target = Join-Path $env:ProgramFiles 'more_keyboard'
$files = [ordered]@{
  'more_keyboard.dll' = Join-Path $BuildFolder 'windows\more_keyboard.dll'
  'mk_server.exe'     = Join-Path $BuildFolder 'windows\mk_server.exe'
  'dict\pinyin.tsv'   = Join-Path $repo 'data\dict\pinyin.tsv'
  'dict\german.tsv'   = Join-Path $repo 'data\dict\german.tsv'
  'dict\README.md'    = Join-Path $repo 'data\dict\README.md'
}
foreach ($source in $files.Values) {
  if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing file: $source" }
}

$stop = $null
if ([Threading.EventWaitHandle]::TryOpenExisting('Local\more_keyboard.stop', [ref]$stop)) {
  [void]$stop.Set()
  $stop.Dispose()
  Get-Process mk_server -ErrorAction SilentlyContinue | Wait-Process -Timeout 10 -ErrorAction SilentlyContinue
}

New-Item -ItemType Directory -Force (Join-Path $target 'dict') | Out-Null
Get-ChildItem -LiteralPath $target -Filter '*.old' | Remove-Item -ErrorAction SilentlyContinue
foreach ($name in $files.Keys) {
  $path = Join-Path $target $name
  # Programs that are running keep the old DLL open. It can be renamed, not overwritten.
  if ($name -like '*.dll' -and (Test-Path -LiteralPath $path)) {
    Rename-Item -LiteralPath $path "$name.$([DateTime]::Now.Ticks).old"
  }
  Copy-Item -LiteralPath $files[$name] $path -Force
}

$p = Start-Process regsvr32.exe -ArgumentList '/s', "`"$(Join-Path $target 'more_keyboard.dll')`"" -Wait -PassThru
if ($p.ExitCode -ne 0) { throw "Registration failed (regsvr32 exit code $($p.ExitCode))." }
"Installed in $target."
'Add it under Settings > Time & language > Language & region > (German or Chinese) > Language options > Keyboards.'
