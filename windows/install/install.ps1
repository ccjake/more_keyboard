# Installs the input method for all users. Run as administrator.
# Changes: files in "C:\Program Files\more_keyboard" and the registration done
# by more_keyboard.dll. uninstall.ps1 reverts both.
# Without -BuildFolder it installs the files next to it, as in the release package.
param([string]$BuildFolder, [switch]$Pause)
$ErrorActionPreference = 'Stop'
try {

$identity = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Please run this script as administrator.'
}

$target = Join-Path $env:ProgramFiles 'more_keyboard'
$names = 'more_keyboard.dll', 'mk_server.exe', 'dict\pinyin.tsv', 'dict\german.tsv', 'dict\english.tsv', 'dict\chinese.lm', 'dict\README.md'
$files = [ordered]@{}
foreach ($name in $names) {
  if (-not $BuildFolder) { $files[$name] = Join-Path $PSScriptRoot $name }
  elseif ($name -like 'dict\*') { $files[$name] = Join-Path (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent) "data\$name" }
  else { $files[$name] = Join-Path $BuildFolder "windows\$name" }
}
foreach ($source in $files.Values) {
  if (-not (Test-Path -LiteralPath $source -PathType Leaf)) { throw "Missing file: $source" }
}

function Stop-Server {
  $stop = $null
  if ([Threading.EventWaitHandle]::TryOpenExisting('Local\more_keyboard.stop', [ref]$stop)) {
    [void]$stop.Set()
    $stop.Dispose()
    Get-Process mk_server -ErrorAction SilentlyContinue | Wait-Process -Timeout 10 -ErrorAction SilentlyContinue
  }
}
Stop-Server

New-Item -ItemType Directory -Force (Join-Path $target 'dict') | Out-Null
Get-ChildItem -LiteralPath $target -Filter '*.old' | Remove-Item -ErrorAction SilentlyContinue
# Up to version 0.8 chinese.lm was another file.
Remove-Item -LiteralPath (Join-Path $target 'dict\bigram.tsv') -ErrorAction SilentlyContinue
foreach ($name in $files.Keys) {
  $path = Join-Path $target $name
  # Programs that are running keep the old DLL open, and typing in one of them starts the old
  # server again at any time. Open files can be renamed, not overwritten.
  if ($name -notlike 'dict\*' -and (Test-Path -LiteralPath $path)) {
    Rename-Item -LiteralPath $path "$name.$([DateTime]::Now.Ticks).old"
  }
  Copy-Item -LiteralPath $files[$name] $path -Force
  # Files from a downloaded zip carry a "from the internet" mark.
  Unblock-File -LiteralPath $path
}

# A server that was started while the files were copied. The next key press starts the new one.
Stop-Server

$p = Start-Process regsvr32.exe -ArgumentList '/s', "`"$(Join-Path $target 'more_keyboard.dll')`"" -Wait -PassThru
if ($p.ExitCode -ne 0) { throw "Registration failed (regsvr32 exit code $($p.ExitCode))." }
"Installed in $target."
'Add it under Settings > Time & language > Language & region > (German or Chinese) > Language options > Keyboards.'
} finally {
  if ($Pause) { Read-Host 'Press Enter to close' | Out-Null }
}
