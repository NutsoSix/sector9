; SECTOR-9 installer (Inno Setup 6.7+). Built by installer\build.ps1, which unpacks the release zip
; (tools\package.ps1) into dist\stage and compiles this script; the payload is the same files as the zip.
;
;   * SECTOR-9.vst3        -> VST3 folder (own page)
;   * SECTOR-9.clap        -> CLAP folder (own page)
;   * SECTOR-9.exe         -> app folder (standalone, ASIO), optional
;   * USER_GUIDE.md, README, LICENSE, THIRD-PARTY, licenses\ -> app folder
;
; "Install for all users" (admin, default): Common Files\VST3 and \CLAP, Program Files.
; "Install for me only": %LOCALAPPDATA%\Programs\Common\VST3 and \CLAP (the per-user plugin folders), no admin.
;
; Silent test install:  Setup.exe /VERYSILENT /CURRENTUSER /DIR=<dir> /VST3DIR=<dir> /CLAPDIR=<dir>

#ifndef AppVersion
  #define AppVersion "0.3.1"
#endif
#ifndef Payload
  #define Payload "..\dist\stage"
#endif
#define ProductName "SECTOR-9"
#define Publisher "NutsoSix"
#define AppURL "https://github.com/NutsoSix/sector9"
#define ExeName "SECTOR-9.exe"

[Setup]
AppId={{B3100B4D-63DB-425B-ABC6-418C95D8A0D3}
AppName={#ProductName}
AppVersion={#AppVersion}
AppVerName={#ProductName} {#AppVersion}
AppPublisher={#Publisher}
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
DefaultDirName={autopf}\{#ProductName}
DefaultGroupName={#ProductName}
DisableProgramGroupPage=yes
DisableDirPage=no
AlwaysShowDirOnReadyPage=yes
LicenseFile={#Payload}\LICENSE
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=dialog commandline
OutputDir=..\dist
OutputBaseFilename=SECTOR-9-{#AppVersion}-Windows-Setup
SetupIconFile=icon.ico
UninstallDisplayIcon={app}\icon.ico
UninstallDisplayName={#ProductName} {#AppVersion}
Compression=lzma2/ultra64
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
CloseApplications=yes
CloseApplicationsFilter=*.exe,*.vst3,*.clap
WizardStyle=modern dark
WizardBackColor=#1B1D20
WizardImageFile=wizard_side@1x.png,wizard_side@2x.png,wizard_side@3x.png
WizardSmallImageFile=wizard_small@1x.png,wizard_small@2x.png,wizard_small@3x.png
WizardSizePercent=110
VersionInfoVersion={#AppVersion}.0
VersionInfoCompany={#Publisher}
VersionInfoDescription={#ProductName} installer
VersionInfoProductName={#ProductName}
VersionInfoProductVersion={#AppVersion}

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Messages]
WelcomeLabel1=SECTOR-9 {#AppVersion}
WelcomeLabel2=Legacy disk sampler: plays Akai, E-mu, Ensoniq, Kurzweil and Roland sampler disks through models of the original converters.%n%n  •  Drop a disk image: samples on 16 pads, programs across the keyboard%n  •  7 machine models (S950, S1000, S-550, S-760, EPS, ASR-10, Clean)%n  •  Chop, stretch, layers, mod matrix, print to WAV%n  •  VST3, CLAP and a standalone app with ASIO%n%nClose your DAW before continuing, so the plugins can be replaced.
SelectDirLabel3=Setup will install the standalone app and the user guide into this folder. (The VST3 and CLAP folders get their own pages next.)

[Types]
Name: "full"; Description: "Full: VST3 + CLAP + standalone app"
Name: "plugins"; Description: "Plugins only (VST3 + CLAP)"
Name: "custom"; Description: "Custom"; Flags: iscustom

[Components]
Name: "vst3"; Description: "VST3 plugin"; Types: full plugins custom
Name: "clap"; Description: "CLAP plugin"; Types: full plugins custom
Name: "standalone"; Description: "Standalone app (ASIO / Windows Audio)"; Types: full custom

[Tasks]
Name: "desktopicon"; Description: "Create a desktop shortcut for the standalone app"; GroupDescription: "{cm:AdditionalIcons}"; Components: standalone

[InstallDelete]
; Replace the VST3 bundle cleanly (no old files left inside it).
Type: filesandordirs; Name: "{code:GetVst3Dir}\SECTOR-9.vst3"; Components: vst3

[Files]
Source: "{#Payload}\VST3\SECTOR-9.vst3\*"; DestDir: "{code:GetVst3Dir}\SECTOR-9.vst3"; Components: vst3; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#Payload}\CLAP\SECTOR-9.clap"; DestDir: "{code:GetClapDir}"; Components: clap; Flags: ignoreversion
Source: "{#Payload}\Standalone\{#ExeName}"; DestDir: "{app}"; Components: standalone; Flags: ignoreversion
Source: "icon.ico"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\docs\USER_GUIDE.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Payload}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Payload}\CHANGELOG.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Payload}\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion
Source: "{#Payload}\THIRD-PARTY.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Payload}\BUILD.txt"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Payload}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{group}\{#ProductName}"; Filename: "{app}\{#ExeName}"; Components: standalone
Name: "{group}\SECTOR-9 User Guide"; Filename: "{win}\notepad.exe"; Parameters: """{app}\USER_GUIDE.md"""; IconFilename: "{app}\icon.ico"
Name: "{group}\Uninstall {#ProductName}"; Filename: "{uninstallexe}"; IconFilename: "{app}\icon.ico"
Name: "{autodesktop}\{#ProductName}"; Filename: "{app}\{#ExeName}"; Components: standalone; Tasks: desktopicon

[Run]
Filename: "{app}\{#ExeName}"; Description: "Launch the SECTOR-9 standalone"; Flags: postinstall skipifsilent nowait unchecked; Components: standalone
Filename: "{win}\notepad.exe"; Parameters: """{app}\USER_GUIDE.md"""; Description: "Read the user guide"; Flags: postinstall skipifsilent nowait

[UninstallDelete]
Type: dirifempty; Name: "{app}\licenses"
Type: dirifempty; Name: "{app}"

[Code]
var
  Vst3Page, ClapPage: TInputDirWizardPage;

function PluginRoot: String;
begin
  if IsAdminInstallMode then
    Result := ExpandConstant('{commoncf64}')
  else
    Result := ExpandConstant('{localappdata}\Programs\Common');
end;

function MakePage(After: Integer; Kind, Param, Previous: String): TInputDirWizardPage;
var
  Initial: String;
begin
  Result := CreateInputDirPage(After, Kind + ' Plugin Folder',
    'Where should SECTOR-9.' + Lowercase(Kind) + ' be installed?',
    'The standard ' + Kind + ' folder is scanned by every DAW. If you choose another folder, ' +
    'add it to your DAW''s plugin paths.', False, '');
  Result.Add(Kind + ' folder:');
  Initial := ExpandConstant('{param:' + Param + '|}');
  if Initial = '' then
    Initial := GetPreviousData(Previous, PluginRoot + '\' + Kind);
  Result.Values[0] := Initial;
end;

procedure InitializeWizard;
begin
  Vst3Page := MakePage(wpSelectComponents, 'VST3', 'VST3DIR', 'Vst3Dir');
  ClapPage := MakePage(Vst3Page.ID, 'CLAP', 'CLAPDIR', 'ClapDir');
end;

function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := ((PageID = Vst3Page.ID) and not WizardIsComponentSelected('vst3')) or
            ((PageID = ClapPage.ID) and not WizardIsComponentSelected('clap'));
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'Vst3Dir', Vst3Page.Values[0]);
  SetPreviousData(PreviousDataKey, 'ClapDir', ClapPage.Values[0]);
end;

function GetVst3Dir(Param: String): String;
begin
  Result := RemoveBackslashUnlessRoot(Vst3Page.Values[0]);
end;

function GetClapDir(Param: String): String;
begin
  Result := RemoveBackslashUnlessRoot(ClapPage.Values[0]);
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo,
  MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := 'Install locations:' + NewLine;
  if WizardIsComponentSelected('vst3') then Result := Result + Space + 'VST3:  ' + GetVst3Dir('') + NewLine;
  if WizardIsComponentSelected('clap') then Result := Result + Space + 'CLAP:  ' + GetClapDir('') + NewLine;
  Result := Result + Space + 'App and user guide:  ' + ExpandConstant('{app}') + NewLine;
  if MemoTypeInfo <> '' then Result := Result + NewLine + MemoTypeInfo + NewLine;
  if MemoComponentsInfo <> '' then Result := Result + NewLine + MemoComponentsInfo + NewLine;
  if MemoTasksInfo <> '' then Result := Result + NewLine + MemoTasksInfo + NewLine;
end;

procedure CurPageChanged(CurPageID: Integer);
var
  Text: String;
begin
  if CurPageID = wpFinished then
  begin
    Text := 'SECTOR-9 {#AppVersion} is installed.' + #13#10#13#10;
    if WizardIsComponentSelected('vst3') then
      Text := Text + 'VST3:  ' + AddBackslash(GetVst3Dir('')) + 'SECTOR-9.vst3' + #13#10;
    if WizardIsComponentSelected('clap') then
      Text := Text + 'CLAP:  ' + AddBackslash(GetClapDir('')) + 'SECTOR-9.clap' + #13#10;
    if WizardIsComponentSelected('standalone') then
      Text := Text + 'Standalone:  ' + ExpandConstant('{app}\{#ExeName}') + #13#10 +
              '(pick your ASIO interface in Options > Audio/MIDI Settings)' + #13#10;
    Text := Text + #13#10 + 'Rescan plugins in your DAW: SECTOR-9 is an instrument, vendor Sector9. ' +
            'Then drop a disk image on its window.';
    WizardForm.FinishedLabel.Caption := Text;
    WizardForm.AdjustLabelHeight(WizardForm.FinishedLabel);
    WizardForm.RunList.Top := WizardForm.FinishedLabel.Top + WizardForm.FinishedLabel.Height + ScaleY(10);
    WizardForm.RunList.Height := WizardForm.FinishedPage.ClientHeight - WizardForm.RunList.Top - ScaleY(4);
  end;
end;
