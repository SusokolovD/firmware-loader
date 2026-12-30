#ifndef StageDir
  #error Run build-installer.cmd to create the setup package
#endif
#ifndef FirmwareVersion
  #error Required VERSION from CMake
#endif

[Setup]
AppId={code:FirmwareAppId}
AppName=Firmware Loader
AppVersion={#FirmwareVersion}
VersionInfoDescription=Firmware Loader Setup
VersionInfoProductName=Firmware Loader
VersionInfoVersion={#FirmwareVersion}.0
VersionInfoProductVersion={#FirmwareVersion}.0
DefaultDirName={localappdata}\Programs\Firmware Loader
DefaultGroupName=Firmware Loader
UninstallDisplayIcon={app}\FirmwareLoader.exe
SetupIconFile=..\assets\firmware.ico
WizardStyle=modern dynamic
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
DisableDirPage=no
DisableProgramGroupPage=no
AllowNoIcons=yes
ChangesEnvironment=yes
UsePreviousAppDir=yes
UsePreviousLanguage=no
UsePreviousSetupType=yes
UsePreviousTasks=yes
CloseApplications=no
RestartApplications=no
Compression=lzma2
SolidCompression=yes
OutputBaseFilename=FirmwareLoader-{#FirmwareVersion}-Setup
ShowLanguageDialog=yes

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
russian.StandardType=Стандартная установка
english.StandardType=Standard installation
russian.FullType=Полная установка
english.FullType=Full installation
russian.CustomType=Выборочная установка
english.CustomType=Custom installation
russian.Core=Firmware Loader и консольная утилита
english.Core=Firmware Loader and command-line tool
russian.UsbTool=USB Driver Tool (только копирование файлов)
english.UsbTool=USB Driver Tool (copy files only)
russian.AddPath=Добавить каталог с fwloader.exe в PATH текущего пользователя
english.AddPath=Add the folder containing fwloader.exe to the current user's PATH
russian.CliOptions=Командная строка
english.CliOptions=Command line
russian.StartApp=Запустить Firmware Loader
english.StartApp=Launch Firmware Loader

[Types]
Name: "standard"; Description: "{cm:StandardType}"
Name: "full"; Description: "{cm:FullType}"
Name: "custom"; Description: "{cm:CustomType}"; Flags: iscustom

[Components]
Name: "core"; Description: "{cm:Core}"; Types: standard full custom; Flags: fixed
Name: "xpack"; Description: "OpenOCD xPack (STM32, Cortex-M)"; Types: standard full
Name: "microsemi"; Description: "OpenOCD Microsemi (SmartFusion A2F, FlashPro)"; Types: standard full
Name: "espressif"; Description: "OpenOCD Espressif"; Types: full
Name: "usbtool"; Description: "{cm:UsbTool}"; Types: full

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked
Name: "addpath"; Description: "{cm:AddPath}"; GroupDescription: "{cm:CliOptions}"; Flags: unchecked

[Files]
Source: "{#StageDir}\FirmwareLoader.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\fwloader.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\*.dll"; DestDir: "{app}"; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#StageDir}\VERSION"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#StageDir}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs skipifsourcedoesntexist
Source: "{#StageDir}\config\catalog.json"; DestDir: "{app}\config"; Flags: ignoreversion
Source: "{#StageDir}\openocd-builds\README.md"; DestDir: "{app}\openocd-builds"; Flags: ignoreversion
Source: "{#StageDir}\openocd-builds\xpack\*"; DestDir: "{app}\openocd-builds\xpack"; Components: xpack; Flags: ignoreversion recursesubdirs
Source: "{#StageDir}\openocd\*"; DestDir: "{app}\openocd"; Components: microsemi; Flags: ignoreversion recursesubdirs
Source: "{#StageDir}\openocd-builds\espressif\*"; DestDir: "{app}\openocd-builds\espressif"; Components: espressif; Flags: ignoreversion recursesubdirs
Source: "{#StageDir}\UsbDriverTool\*"; DestDir: "{app}\UsbDriverTool"; Components: usbtool; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{group}\Firmware Loader"; Filename: "{app}\FirmwareLoader.exe"; WorkingDir: "{app}"
Name: "{userdesktop}\Firmware Loader"; Filename: "{app}\FirmwareLoader.exe"; WorkingDir: "{app}"; Tasks: desktopicon
Name: "{group}\USB Driver Tool"; Filename: "{app}\UsbDriverTool\UsbDriverTool.exe"; WorkingDir: "{app}\UsbDriverTool"; Components: usbtool

[Run]
Filename: "{app}\FirmwareLoader.exe"; Description: "{cm:StartApp}"; WorkingDir: "{app}"; Flags: nowait postinstall skipifsilent unchecked

#include "UserPath.iss"
