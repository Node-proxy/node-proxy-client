; Product identity: defaults mirror brand.env; script/build_installer.sh passes the real values with /D.
#ifndef AppName
  #define AppName "Node Proxy Client"
#endif
#ifndef AppExe
  #define AppExe "NodeProxyClient"
#endif
#ifndef CoreExe
  #define CoreExe "NodeProxyCore"
#endif
#ifndef BrandId
  #define BrandId "nodeproxy"
#endif
#ifndef Publisher
  #define Publisher "Node Proxy"
#endif
#ifndef AppIdGuid
  #define AppIdGuid "6F1C2E7A-4B8D-4C1E-9E52-3A7D0B9C5F21"
#endif
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef AppVersionMajor
  #define AppVersionMajor "0"
#endif
#ifndef AppVersionMinor
  #define AppVersionMinor "0"
#endif
#ifndef AppVersionPatch
  #define AppVersionPatch "0"
#endif
#ifndef AppVersionBuild
  #define AppVersionBuild "0"
#endif

[Setup]
AppId={{{#AppIdGuid}}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher={#Publisher}
VersionInfoVersion={#AppVersionMajor}.{#AppVersionMinor}.{#AppVersionPatch}.{#AppVersionBuild}
VersionInfoProductName={#AppName}
VersionInfoDescription={#AppName} Setup
VersionInfoCopyright={#Publisher}
SourceDir=..
OutputDir=deployment
OutputBaseFilename={#AppExe}Setup
SetupIconFile=res\Throne.ico
UninstallDisplayName={#AppName}
UninstallDisplayIcon={app}\{#AppExe}.exe
WizardStyle=modern
; The kill switch service (SYSTEM) and its firewall rules need an administrator install.
PrivilegesRequired=admin
DefaultDirName={code:DefaultInstallDir}
DirExistsWarning=no
DisableProgramGroupPage=yes
ArchitecturesInstallIn64BitMode=win64
CloseApplications=force
RestartApplications=no
; Uninstall removes the associations {#AppName} registers at runtime, so Explorer has to reload them.
ChangesAssociations=yes
Compression=lzma2/ultra64
SolidCompression=yes
LZMAUseSeparateProcess=yes
LZMANumBlockThreads=4
; The default block is 4x the dictionary (256 MB), which would leave two of the four threads idle.
LZMABlockSize=118784

[Messages]
SelectDirBrowseLabel=To continue, click Next. If the folder you choose is not named {#AppName}, Setup creates a {#AppName} folder inside it, so uninstalling only ever removes {#AppName}'s own folder.

[Files]
Source: "deployment\windows-amd64\*"; DestDir: "{app}"; Excludes: "*.pdb"; Flags: ignoreversion skipifsourcedoesntexist; Check: IsX64OS; MinVersion: 10.0.17763
Source: "deployment\windowslegacy-amd64\*"; DestDir: "{app}"; Excludes: "*.pdb"; Flags: ignoreversion skipifsourcedoesntexist; Check: IsX64OS; OnlyBelowVersion: 10.0.17763
Source: "deployment\windows-arm64\*"; DestDir: "{app}"; Excludes: "*.pdb"; Flags: ignoreversion skipifsourcedoesntexist; Check: IsArm64
Source: "deployment\windowslegacy-386\*"; DestDir: "{app}"; Excludes: "*.pdb"; Flags: ignoreversion skipifsourcedoesntexist; Check: IsX86OS

[Icons]
Name: "{autoprograms}\{#AppName}"; Filename: "{app}\{#AppExe}.exe"
Name: "{autodesktop}\{#AppName}"; Filename: "{app}\{#AppExe}.exe"
; Emergency exit from the kill switch (SPEC 3.8): ThroneCore asks for administrator rights itself, then removes every
; firewall rule of the guard service, boot-time ones included, and leaves the service disarmed.
Name: "{autoprograms}\Remove network block"; Filename: "{app}\{#CoreExe}.exe"; Parameters: "--unblock --pause"; Comment: "Removes the kill switch's network block (needs administrator rights)"

[Registry]
Root: HKA; Subkey: "Software\{#AppExe}"; ValueType: string; ValueName: "InstallPath"; ValueData: "{app}"; Flags: uninsdeletekey

[UninstallDelete]
Type: files; Name: "{app}\updater.old"

[Run]
; An all-users install sits in Program Files, where only administrators write, so the kill switch's guard service can run
; from it. A per-user install gets the service from the core elevation grant instead (its protected copy in Program Files).
Filename: "{app}\{#CoreExe}.exe"; Parameters: "--install-guard-service"; StatusMsg: "Installing the kill switch service..."; Flags: runhidden waituntilterminated; Check: IsAdminInstallMode
Filename: "{app}\{#AppExe}.exe"; Description: "{cm:LaunchProgram,{#AppName}}"; Flags: postinstall nowait skipifsilent

[UninstallRun]
; Removes this user's elevated-core task and protected ThroneCore copy; asks for UAC only when there is one. The guard service
; and every rule of the kill switch are already gone by now: InitializeUninstall runs --unblock --remove-service first.
Filename: "{app}\{#AppExe}.exe"; Parameters: "--elevated-helper uninstall"; Flags: runhidden waituntilterminated; RunOnceId: "RevokeCoreElevation"

[Code]
const
  LegacyUninstall = 'Microsoft\Windows\CurrentVersion\Uninstall\{#AppExe}';

var
  DeleteUserData: Boolean;

// The NSIS installer was 32-bit, so on 64-bit Windows its HKLM keys sit under WOW6432Node of this installer's 64-bit view.
function LegacyKey(const SubKey: String): String;
begin
  if IsAdminInstallMode and Is64BitInstallMode then
    Result := 'Software\WOW6432Node\' + SubKey
  else
    Result := 'Software\' + SubKey;
end;

function LegacyValue(const SubKey, Name: String; var Value: String): Boolean;
begin
  if IsAdminInstallMode then
    Result := RegQueryStringValue(HKEY_LOCAL_MACHINE, LegacyKey(SubKey), Name, Value)
  else
    Result := RegQueryStringValue(HKEY_CURRENT_USER, LegacyKey(SubKey), Name, Value);
  Result := Result and (Value <> '');
end;

function SameAsApp(const Dir: String): Boolean;
begin
  Result := CompareText(RemoveBackslashUnlessRoot(Dir), RemoveBackslashUnlessRoot(ExpandConstant('{app}'))) = 0;
end;

// An NSIS install keeps its folder, since {#AppName}'s config lives next to the exe.
function DefaultInstallDir(Param: String): String;
begin
  if LegacyValue('{#AppExe}', 'InstallPath', Result) then
    Exit;
  if IsAdminInstallMode then
    Result := ExpandConstant('{autopf}\{#AppName}')
  else
    Result := ExpandConstant('{localappdata}\{#AppName}');
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Dir, Probe: String;
  Created: Boolean;
begin
  Result := True;
  if CurPageID <> wpSelectDir then
    Exit;
  Dir := RemoveBackslashUnlessRoot(WizardDirValue);
  // Uninstalling can delete <dir>\config, so {#AppName} must get a folder of its own.
  if CompareText(ExtractFileName(Dir), '{#AppName}') <> 0 then
  begin
    Dir := AddBackslash(Dir) + '{#AppName}';
    WizardForm.DirEdit.Text := Dir;
  end;
  if IsAdminInstallMode then
    Exit;
  Created := not DirExists(Dir);
  Probe := AddBackslash(Dir) + '.throne-write-test';
  Result := ForceDirectories(Dir) and SaveStringToFile(Probe, '', False);
  DeleteFile(Probe);
  if Created then
    RemoveDir(Dir);
  if not Result then
    SuppressibleMsgBox('You do not have permission to install to "' + Dir + '".' + #13#10#13#10 +
      'Choose a different folder, or restart Setup and choose to install for all users.', mbError, MB_OK, IDOK);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Dir: String;
  ResultCode: Integer;
begin
  // An all-users install may run the kill switch's guard service from {app}: stop it so its {#CoreExe}.exe can be replaced.
  // Its firewall rules stay in force meanwhile; the [Run] entry starts it again on the new files.
  if (CurStep = ssInstall) and IsAdminInstallMode then
    Exec(ExpandConstant('{sys}\net.exe'), 'stop NodeProxyGuard', '', SW_HIDE, ewWaitUntilTerminated, ResultCode);
  if CurStep <> ssPostInstall then
    Exit;
  // Otherwise the NSIS installer's Apps & Features entry and uninstall.exe outlive the migration and remove these files.
  if LegacyValue(LegacyUninstall, 'InstallLocation', Dir) and SameAsApp(Dir) then
    if IsAdminInstallMode then
      RegDeleteKeyIncludingSubkeys(HKEY_LOCAL_MACHINE, LegacyKey(LegacyUninstall))
    else
      RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, LegacyKey(LegacyUninstall));
  DeleteFile(ExpandConstant('{app}\uninstall.exe'));
end;

procedure StopThrone;
var
  Locator, Service, Processes, Process: Variant;
  Prefix, ExePath: String;
  I: Integer;
  Stopped: Boolean;
begin
  Prefix := Lowercase(AddBackslash(ExpandConstant('{app}')));
  Stopped := False;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Processes := Service.ExecQuery('SELECT * FROM Win32_Process WHERE Name = ''{#AppExe}.exe'' OR Name = ''{#CoreExe}.exe''');
    for I := 0 to Processes.Count - 1 do
    begin
      Process := Processes.ItemIndex(I);
      if not VarIsNull(Process.ExecutablePath) then
      begin
        // Pascal Script converts a Variant to String on assignment, but not when passed as a String parameter.
        ExePath := Process.ExecutablePath;
        if Pos(Prefix, Lowercase(ExePath)) = 1 then
        begin
          Process.Terminate(0);
          Stopped := True;
        end;
      end;
    end;
  except
    Log('Could not stop {#AppName}: ' + GetExceptionMessage);
  end;
  if Stopped then
    Sleep(1000);
end;

// {#AppName} writes these at runtime; an entry that points at another copy by now belongs to that copy.
function PointsAtApp(const SubKey: String): Boolean;
var
  Command: String;
begin
  Result := RegQueryStringValue(HKEY_CURRENT_USER, SubKey + '\shell\open\command', '', Command) and
    (Pos(Lowercase(ExpandConstant('{app}\{#AppExe}.exe')), Lowercase(Command)) > 0);
end;

procedure RemoveOpenWith(const Ext: String);
begin
  RegDeleteValue(HKEY_CURRENT_USER, 'Software\Classes\' + Ext + '\OpenWithProgids', '{#AppExe}.Config');
end;

procedure RemoveAssociations;
begin
  if PointsAtApp('Software\Classes\{#BrandId}') then
    RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\Classes\{#BrandId}');
  if PointsAtApp('Software\Classes\Applications\{#AppExe}.exe') then
    RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\Classes\Applications\{#AppExe}.exe');
  if not PointsAtApp('Software\Classes\{#AppExe}.Config') then
    Exit;
  RegDeleteKeyIncludingSubkeys(HKEY_CURRENT_USER, 'Software\Classes\{#AppExe}.Config');
  RemoveOpenWith('.json');
  RemoveOpenWith('.conf');
  RemoveOpenWith('.yaml');
  RemoveOpenWith('.yml');
  // Claimed before 1.3.
  RemoveOpenWith('.ini');
  RemoveOpenWith('.txt');
end;

// {#AppName} writes these to HKLM when it runs elevated, so a per-user uninstall lacks the rights to remove them.
procedure RemoveCrashDumpKey(const ExeName: String);
var
  SubKey, Folder: String;
begin
  SubKey := 'SOFTWARE\Microsoft\Windows\Windows Error Reporting\LocalDumps\' + ExeName;
  if not RegQueryStringValue(HKEY_LOCAL_MACHINE, SubKey, 'DumpFolder', Folder) then
    Exit;
  Folder := Lowercase(AddBackslash(Folder));
  if (Pos(Lowercase(AddBackslash(ExpandConstant('{app}'))), Folder) = 1) or
     (Pos(Lowercase(ExpandConstant('{localappdata}\{#AppName}\')), Folder) = 1) then
    RegDeleteKeyIncludingSubkeys(HKEY_LOCAL_MACHINE, SubKey);
end;

// Before anything is removed: the guard service (another user's grant, or an all-users install) and every rule of the kill
// switch, boot-time ones included (--unblock --remove-service, elevated, so a per-user uninstall shows a UAC prompt here).
// Uninstalling without that would delete the only tool that lifts a block which survives reboots, so a failure or a declined
// prompt cancels the uninstall.
function InitializeUninstall(): Boolean;
var
  Core: String;
  ResultCode: Integer;
begin
  Result := True;
  Core := ExpandConstant('{app}\{#CoreExe}.exe');
  // Nothing here could lift the block anyway.
  if not FileExists(Core) then
    Exit;
  if ShellExec('runas', Core, '--unblock --remove-service', '', SW_HIDE, ewWaitUntilTerminated, ResultCode) and (ResultCode = 0) then
    Exit;
  Result := False;
  SuppressibleMsgBox('The kill switch''s network block could not be removed (code ' + IntToStr(ResultCode) + '), so {#AppName} was ' +
    'not uninstalled: uninstalling now could leave this computer without internet access.' + #13#10#13#10 +
    'Run the uninstaller again and allow the administrator prompt, or run "Remove network block" from the Start menu first.',
    mbError, MB_OK, IDOK);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App: String;
begin
  App := ExpandConstant('{app}');
  if CurUninstallStep = usUninstall then
  begin
    StopThrone;
    RemoveAssociations;
    RemoveCrashDumpKey('{#AppExe}.exe');
    RemoveCrashDumpKey('{#CoreExe}.exe');
    DeleteUserData := SuppressibleMsgBox('Also delete your {#AppName} profiles, settings and logs?' + #13#10#13#10 +
      'Choose No if you plan to reinstall {#AppName} later and want to keep them.', mbConfirmation, MB_YESNO, IDYES) = IDYES;
  end
  else if (CurUninstallStep = usPostUninstall) and DeleteUserData then
  begin
    if FileExists(App + '\config\throne.db') then
      DelTree(App + '\config', True, True, True);
    // Where {#AppName} keeps its config when its own folder is not writable (Qt's AppConfigLocation).
    DelTree(ExpandConstant('{localappdata}\{#AppName}\config'), True, True, True);
    RemoveDir(ExpandConstant('{localappdata}\{#AppName}'));
    DelTree(ExpandConstant('{userappdata}\{#AppName}'), True, True, True);
    RemoveDir(App);
  end;
end;
