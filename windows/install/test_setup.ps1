# Installs, updates and uninstalls with the real setup program.
#   test_setup.ps1 -Iscc <ISCC.exe> -Bin <folder>     in a temporary folder, without registering; no administrator needed
#   test_setup.ps1 -Setup <setup.exe>                 the real thing, for all users: only on a machine without the input method
param([string]$Iscc, [string]$Bin, [string]$Setup)
$ErrorActionPreference = 'Stop'
$script:failures = 0
function Check([bool]$ok, [string]$name) {
  if ($ok) { "ok    $name" } else { "FAIL  $name"; $script:failures++ }
}
function Run([string]$file, [string[]]$options) {
  $p = Start-Process -FilePath $file -ArgumentList $options -PassThru
  if (-not $p.WaitForExit(180000)) { $p.Kill(); throw "$file does not end" }
  $p.ExitCode
}
# The uninstaller goes on in a copy of itself, so its end is not the end: waits until $done.
function Uninstall([string]$folder, [string[]]$options, [scriptblock]$done) {
  [void](Run (Join-Path $folder 'unins000.exe') (@('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART') + $options))
  for ($i = 0; $i -lt 200 -and -not (& $done); $i++) { Start-Sleep -Milliseconds 100 }
}
$silent = '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'

if ($Setup) {
  $app = Join-Path $env:ProgramFiles 'more_keyboard'
  $class = 'HKLM:\SOFTWARE\Classes\CLSID\{B0A3C5E1-7D52-4F0B-9C36-5E8B1F6A2D74}'
  $profiles = 'HKLM:\SOFTWARE\Microsoft\CTF\TIP\{B0A3C5E1-7D52-4F0B-9C36-5E8B1F6A2D74}\LanguageProfile'
  $entry = 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\{5D0C9B1E-64B7-4B0E-9A53-2F7C1E8D6A40}_is1'
  if ((Test-Path $app) -or (Test-Path $class)) { throw 'The input method is already installed here.' }
  foreach ($round in 'install', 'install again') {
    Check ((Run $Setup $silent) -eq 0) "$round`: exit code"
    Check ((Test-Path "$app\mk_server.exe") -and (Test-Path "$app\dict\chinese.lm")) "$round`: files"
    Check ((Get-ItemProperty "$class\InprocServer32" -ErrorAction SilentlyContinue).'(default)' -eq "$app\more_keyboard.dll") "$round`: registered"
    Check (@(Get-ChildItem $profiles -ErrorAction SilentlyContinue).Count -eq 2) "$round`: for two languages"
    $shown = Get-ItemProperty $entry -ErrorAction SilentlyContinue
    Check ($shown.DisplayName -eq '多元输入法' -and $shown.DisplayVersion -and $shown.DisplayIcon -like '*mk_server.exe*') "$round`: in the list of apps"
  }
  Uninstall $app @() { -not (Test-Path $app) }
  Check (-not (Test-Path $class) -and -not (Test-Path $entry)) 'uninstall: no longer registered'
  Check (-not (Test-Path $app)) 'uninstall: no files left'
} else {
  $root = Join-Path ([IO.Path]::GetTempPath()) ("mk_setup_test_" + [Guid]::NewGuid().ToString('N'))
  $app = Join-Path $root 'app'
  New-Item -ItemType Directory (Join-Path $app 'dict') | Out-Null
  $program = $null; $server = $null; $library = [IntPtr]::Zero
  Add-Type -Namespace MkTest -Name Dll -MemberDefinition '[DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] public static extern IntPtr LoadLibrary(string path); [DllImport("kernel32")] public static extern bool FreeLibrary(IntPtr library);'
  try {
    & $Iscc /Q "/DVersion=9.8.7" "/DBin=$((Resolve-Path $Bin).Path)" "/DTestDir=$app" "/O$root" /Ftest-setup (Join-Path $PSScriptRoot 'setup.iss')
    if ($LASTEXITCODE -ne 0) { throw 'ISCC failed' }
    $test = Join-Path $root 'test-setup.exe'
    $repo = Split-Path (Split-Path $PSScriptRoot -Parent) -Parent
    $new = @{ 'more_keyboard.dll' = "$Bin\more_keyboard.dll"; 'mk_server.exe' = "$Bin\mk_server.exe" }
    foreach ($f in 'pinyin.tsv', 'german.tsv', 'english.tsv', 'chinese.lm', 'README.md') { $new["dict\$f"] = "$repo\data\dict\$f" }
    function Same { -not ($new.Keys | Where-Object { -not (Test-Path "$app\$_") -or (Get-FileHash "$app\$_").Hash -ne (Get-FileHash $new[$_]).Hash }) }

    # As the scripts of the zip left it, with both programs in use and a server that keeps a dictionary open.
    Copy-Item "$env:SystemRoot\System32\ping.exe" "$app\mk_server.exe"
    Copy-Item "$env:SystemRoot\System32\version.dll" "$app\more_keyboard.dll"
    foreach ($f in 'bigram.tsv', 'pinyin.tsv') { Set-Content "$app\dict\$f" 'old' }
    $program = Start-Process "$app\mk_server.exe" '-n 300 127.0.0.1' -WindowStyle Hidden -PassThru
    $library = [MkTest.Dll]::LoadLibrary("$app\more_keyboard.dll")
    if ($library -eq [IntPtr]::Zero) { throw 'cannot load the DLL' }
    $code = @"
`$e = New-Object Threading.EventWaitHandle `$false, 'ManualReset', 'Local\mk_setup_test.stop'
`$f = [IO.File]::Open('$app\dict\pinyin.tsv', 'Open', 'Read', 'Read')
Set-Content '$root\ready' 1
[void]`$e.WaitOne(120000); Start-Sleep -Milliseconds 700; `$f.Close(); `$e.Dispose()
"@
    $server = Start-Process powershell -ArgumentList '-NoProfile', '-EncodedCommand', ([Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($code))) -WindowStyle Hidden -PassThru
    for ($i = 0; $i -lt 200 -and -not (Test-Path "$root\ready"); $i++) { Start-Sleep -Milliseconds 100 }
    Check (Test-Path "$root\ready") 'the server of the test runs'

    Check ((Run $test $silent) -eq 0) 'over the zip version: exit code'
    Check (Same) 'over the zip version: all files are the new ones'
    Check ($server.WaitForExit(5000)) 'the server was asked to end'
    Check (-not (Test-Path "$app\dict\bigram.tsv")) 'the old dictionary is gone'
    Check (@(Get-ChildItem $app -Filter *.old).Count -eq 2) 'files in use were moved away'

    Check ((Run $test ($silent + '/FailWith=5')) -eq 100) 'a failed registration gives an exit code'
    [void][MkTest.Dll]::FreeLibrary($library); $library = [IntPtr]::Zero; $program.Kill(); $program.WaitForExit()
    Check ((Run $test $silent) -eq 0 -and (Same)) 'once more'
    Check (@(Get-ChildItem $app -Filter *.old).Count -eq 0) 'nothing old is left'

    $log = "$root\failed.log"
    Uninstall $app @('/FailWith=5', "/LOG=$log") { (Test-Path $log) -and (Get-Content $log -Raw -ErrorAction SilentlyContinue) -match 'Log closed' }
    Check ((Same) -and (Test-Path "$app\unins000.exe")) 'not uninstalled if it cannot be unregistered'
    Uninstall $app @("/LOG=$root\uninstall.log") { -not (Test-Path $app) }
    if (Test-Path $app) { Get-ChildItem $app -Recurse | ForEach-Object FullName; Get-Content "$root\uninstall.log" }
    Check (-not (Test-Path $app)) 'uninstalled'
  } finally {
    if ($library -ne [IntPtr]::Zero) { [void][MkTest.Dll]::FreeLibrary($library) }
    foreach ($p in $program, $server) { if ($p -and -not $p.HasExited) { $p.Kill(); $p.WaitForExit() } }
    Remove-Item -LiteralPath $root -Recurse -Force
  }
}
if ($script:failures) { throw "$script:failures checks failed" }
