# Reverts install.ps1. Run as administrator.
param([switch]$Pause)
$ErrorActionPreference = 'Stop'
try {

$identity = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
  throw 'Please run this script as administrator.'
}

$target = Join-Path $env:ProgramFiles 'more_keyboard'
if (-not (Test-Path -LiteralPath $target)) { 'Not installed.'; return }

$dll = Join-Path $target 'more_keyboard.dll'
if (Test-Path -LiteralPath $dll) {
  $p = Start-Process regsvr32.exe -ArgumentList '/s', '/u', "`"$dll`"" -Wait -PassThru
  if ($p.ExitCode -ne 0) { throw "Unregistering failed (regsvr32 exit code $($p.ExitCode)). No files were removed." }
}

$stop = $null
if ([Threading.EventWaitHandle]::TryOpenExisting('Local\more_keyboard.stop', [ref]$stop)) {
  [void]$stop.Set()
  $stop.Dispose()
  Get-Process mk_server -ErrorAction SilentlyContinue | Wait-Process -Timeout 10 -ErrorAction SilentlyContinue
}

# Only files that install.ps1 put there.
$left = @()
$known = 'dict\pinyin.tsv', 'dict\german.tsv', 'dict\english.tsv', 'dict\chinese.lm', 'dict\bigram.tsv', 'dict\README.md', 'mk_server.exe', 'more_keyboard.dll'
$paths = @($known | ForEach-Object { Join-Path $target $_ }) +
         @(Get-ChildItem -LiteralPath $target -Filter '*.old' | ForEach-Object FullName)
foreach ($path in $paths) {
  if (Test-Path -LiteralPath $path) {
    try { Remove-Item -LiteralPath $path -Force } catch { $left += $path }
  }
}
foreach ($folder in (Join-Path $target 'dict'), $target) {
  if ((Test-Path -LiteralPath $folder) -and -not (Get-ChildItem -LiteralPath $folder -Force)) {
    Remove-Item -LiteralPath $folder
  }
}
if ($left) {
  'Unregistered. These files are still in use. Sign out, sign in and run this script again:'
  $left
} else {
  'Uninstalled.'
}
} finally {
  if ($Pause) { Read-Host 'Press Enter to close' | Out-Null }
}
