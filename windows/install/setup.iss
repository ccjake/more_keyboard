; The Windows installer, made with Inno Setup 6:
;   ISCC /DVersion=1.2.3 /DBin=<folder with more_keyboard.dll and mk_server.exe> /O<folder> setup.iss
; It installs over every earlier version, also over those that came as a zip with scripts.
; What the user has learned and paired is in %LOCALAPPDATA%\more_keyboard; nothing here touches it.
; With /DTestDir=<folder> it needs no administrator, installs there and registers nothing: for test_setup.ps1.

#ifndef Version
  #define Version "dev"
#endif
#ifndef Bin
  #error Bin is missing: /DBin=<folder with more_keyboard.dll and mk_server.exe>
#endif
#define Data "..\..\data\dict"

[Setup]
#ifdef TestDir
AppId=mk_setup_test
DefaultDirName={#TestDir}
PrivilegesRequired=lowest
UsePreviousAppDir=no
#else
AppId={{5D0C9B1E-64B7-4B0E-9A53-2F7C1E8D6A40}
DefaultDirName={commonpf}\more_keyboard
PrivilegesRequired=admin
#endif
AppName=多元输入法
AppVersion={#Version}
AppVerName=多元输入法 {#Version}
AppPublisher=ccjake
AppPublisherURL=https://github.com/ccjake/multi_keyboard
AppSupportURL=https://github.com/ccjake/multi_keyboard/issues
VersionInfoDescription=多元输入法 安装程序
VersionInfoProductName=多元输入法
VersionInfoProductTextVersion={#Version}
#if Version != "dev"
VersionInfoVersion={#Version}
#endif
UninstallDisplayName=多元输入法
UninstallDisplayIcon={app}\mk_server.exe
SetupIconFile=..\tsf\more_keyboard.ico
OutputBaseFilename=more_keyboard-windows-x64-{#Version}-setup
WizardStyle=modern
MinVersion=10.0
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
#ifdef TestDir
Compression=lzma2/fast
#else
Compression=lzma2/max
#endif
SolidCompression=yes
DisableWelcomePage=yes
WizardImageFile=wizard.png
WizardSmallImageFile=..\..\docs\images\icon.png
DisableDirPage=yes
DisableProgramGroupPage=yes
; Every program that is typed in has the DLL open. They need not be closed: see MoveAway.
CloseApplications=no
RestartApplications=no
RestartIfNeededByRun=no
AllowCancelDuringInstall=no
ShowLanguageDialog=auto

[Languages]
Name: "zh"; MessagesFile: "ChineseSimplified.isl"
Name: "en"; MessagesFile: "compiler:Default.isl"

[Messages]
zh.FinishedLabelNoIcons=多元输入法已经装好。第一次安装时，还要在 Windows 里添加它：%n%n设置 > 时间和语言 > 语言和区域 > 中文或德语旁边的“…” > 语言选项 > 添加键盘 > 多元输入法%n%n已经打开的程序要重新打开，才会用上新版。
en.FinishedLabelNoIcons=The input method (多元输入法) is installed. After the first installation, add it in Windows:%n%nSettings > Time & language > Language & region > "…" next to Chinese or German > Language options > Add a keyboard > 多元输入法%n%nPrograms that are open now use the new version after you restart them.

[CustomMessages]
zh.OpenSettings=打开 Windows 的语言设置
en.OpenSettings=Open the language settings of Windows
zh.NotRegistered=文件已经复制，但是没能在 Windows 里注册输入法（代码 %1）。请重新启动电脑，再安装一次。
en.NotRegistered=The files were copied, but the input method could not be registered in Windows (code %1). Please restart the computer and install again.
zh.NotUnregistered=没能在 Windows 里取消注册输入法（代码 %1），所以没有卸载。
en.NotUnregistered=The input method could not be unregistered in Windows (code %1), so nothing was uninstalled.

[InstallDelete]
; Up to version 0.8 chinese.lm was another file.
Type: files; Name: "{app}\dict\bigram.tsv"

[Dirs]
; Also removed if the scripts of an earlier version made them.
Name: "{app}"; Flags: uninsalwaysuninstall
Name: "{app}\dict"; Flags: uninsalwaysuninstall

[Files]
; mk_server.exe comes last: without it nothing can start the server and open the dictionaries meanwhile.
Source: "{#Data}\pinyin.tsv"; DestDir: "{app}\dict"; Flags: ignoreversion
Source: "{#Data}\german.tsv"; DestDir: "{app}\dict"; Flags: ignoreversion
Source: "{#Data}\english.tsv"; DestDir: "{app}\dict"; Flags: ignoreversion
Source: "{#Data}\chinese.lm"; DestDir: "{app}\dict"; Flags: ignoreversion
Source: "{#Data}\README.md"; DestDir: "{app}\dict"; Flags: ignoreversion
Source: "..\..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
; Removed by the code below, because they may be in use.
Source: "{#Bin}\more_keyboard.dll"; DestDir: "{app}"; Flags: ignoreversion uninsneveruninstall; BeforeInstall: MoveAway('more_keyboard.dll')
Source: "{#Bin}\mk_server.exe"; DestDir: "{app}"; Flags: ignoreversion uninsneveruninstall

[Run]
Filename: "ms-settings:regionlanguage"; Description: "{cm:OpenSettings}"; Flags: shellexec postinstall nowait skipifsilent; Check: FirstTime

[Code]
const
  EVENT_MODIFY_STATE = 2;
#ifdef TestDir
  StopEvent = 'Local\mk_setup_test.stop';
#else
  StopEvent = 'Local\more_keyboard.stop';
#endif

var
  WasInstalled: Boolean;
  RegisterCode: Integer;
  ServerMovedTo: String;

function OpenEvent(Access: DWORD; Inherit: BOOL; Name: String): THandle;
  external 'OpenEventW@kernel32.dll stdcall';
function SetEvent(Event: THandle): BOOL;
  external 'SetEvent@kernel32.dll stdcall';
function CloseHandle(Handle: THandle): BOOL;
  external 'CloseHandle@kernel32.dll stdcall';

function FirstTime: Boolean;
begin
  Result := not WasInstalled;
end;

{ Asks the server to end and waits up to 10 seconds. The event is gone when it has ended. }
procedure StopServer;
var
  Event: THandle;
  I: Integer;
begin
  for I := 1 to 100 do begin
    Event := OpenEvent(EVENT_MODIFY_STATE, False, StopEvent);
    if Event = 0 then exit;
    SetEvent(Event);
    CloseHandle(Event);
    Sleep(100);
  end;
  Log('The server did not end.');
end;

{ Files in use can be renamed, not overwritten or deleted. Returns the new name, or nothing. }
function Rename(Name: String): String;
var
  I: Integer;
begin
  Result := '';
  if not FileExists(ExpandConstant('{app}\') + Name) then exit;
  for I := 1 to 1000 do begin
    Result := ExpandConstant('{app}\') + Name + '.' + GetDateTimeString('yyyymmddhhnnss', #0, #0) + '-' + IntToStr(I) + '.old';
    if not FileExists(Result) then break;
  end;
  if not RenameFile(ExpandConstant('{app}\') + Name, Result) then begin
    Log('Cannot rename ' + Name);
    Result := '';
  end;
end;

procedure MoveAway(Name: String);
begin
  Rename(Name);
end;

procedure AtRestart(Path: String);
begin
  if IsAdmin then
    try
      RestartReplace(Path, '');
    except
      Log(GetExceptionMessage);
    end;
end;

{ Those still in use go when Windows starts the next time; that needs an administrator. True if there are some. }
function DeleteOldFiles: Boolean;
var
  Found: TFindRec;
  Path: String;
begin
  Result := False;
  if not FindFirst(ExpandConstant('{app}\*.old'), Found) then exit;
  try
    repeat
      Path := ExpandConstant('{app}\') + Found.Name;
      if not DeleteFile(Path) then begin
        Result := True;
        AtRestart(Path);
      end;
    until not FindNext(Found);
  finally
    FindClose(Found);
  end;
end;

{ 0 if it worked. }
function RegisterDll(Options: String): Integer;
begin
#ifdef TestDir
  Result := StrToIntDef(ExpandConstant('{param:FailWith|0}'), 0);
#else
  if not Exec(ExpandConstant('{sys}\regsvr32.exe'), Options + ' "' + ExpandConstant('{app}\more_keyboard.dll') + '"', '',
              SW_HIDE, ewWaitUntilTerminated, Result) and (Result = 0) then
    Result := -1;
#endif
end;

procedure CurStepChanged(Step: TSetupStep);
begin
  if Step = ssInstall then begin
    WasInstalled := FileExists(ExpandConstant('{app}\more_keyboard.dll'));
    { First the name, so that typing cannot start it again. }
    ServerMovedTo := Rename('mk_server.exe');
    StopServer;
  end;
  if Step = ssPostInstall then begin
    ServerMovedTo := '';
    RegisterCode := RegisterDll('/s');
    if RegisterCode <> 0 then
      SuppressibleMsgBox(FmtMessage(CustomMessage('NotRegistered'), [IntToStr(RegisterCode)]), mbError, MB_OK, IDOK);
    DeleteOldFiles;
  end;
end;

{ The installation failed half way: the earlier version goes on. }
procedure DeinitializeSetup;
begin
  if (ServerMovedTo <> '') and not FileExists(ExpandConstant('{app}\mk_server.exe')) then
    RenameFile(ServerMovedTo, ExpandConstant('{app}\mk_server.exe'));
end;

function GetCustomSetupExitCode: Integer;
begin
  if RegisterCode <> 0 then Result := 100 else Result := 0;
end;

procedure CurUninstallStepChanged(Step: TUninstallStep);
var
  Code: Integer;
begin
  if (Step = usUninstall) and FileExists(ExpandConstant('{app}\more_keyboard.dll')) then begin
    Code := RegisterDll('/s /u');
    if Code <> 0 then begin
      SuppressibleMsgBox(FmtMessage(CustomMessage('NotUnregistered'), [IntToStr(Code)]), mbError, MB_OK, IDOK);
      Abort;
    end;
    Rename('mk_server.exe');
    StopServer;
    Rename('more_keyboard.dll');
  end;
  if Step = usPostUninstall then begin
    { New names, so that this cannot delete a version installed before Windows starts again. }
    if DeleteOldFiles then AtRestart(ExpandConstant('{app}'))  { only if it is empty then }
    else RemoveDir(ExpandConstant('{app}'));
  end;
end;
