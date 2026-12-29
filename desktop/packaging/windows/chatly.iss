; Chatly CUI 桌面端 Windows 安装器（Inno Setup 6，022 T062）。
; 不要直接编译：由 desktop/packaging/windows/package.sh 在 Windows 机器上调用 ISCC，传入
;   /DSourceDir=<便携目录> /DOutputDir=<输出目录> /DOutputName=<ASCII 文件名> /DAppVersion=x.y.z /DBuildNumber=n
;   /DCommit=<短提交> /DEdition=normal|es|zh
; 显示名与 AUMID 按 Edition 在本文件里取（与 desktop/src/edition.c 同一张表；中文不经命令行传，避免代码页问题）。
; AppId 沿用 Flutter 版 desktop-flutter/installer/redcode-im.iss（D33）：三种版本与 Flutter 版互相覆盖升级。
#ifndef SourceDir
  #error SourceDir 未定义，请通过 desktop/packaging/windows/package.sh 构建
#endif
#ifndef OutputDir
  #error OutputDir 未定义
#endif
#ifndef OutputName
  #define OutputName "Chatly-windows-x64-setup"
#endif
#ifndef AppVersion
  #define AppVersion "0.0.0"
#endif
#ifndef BuildNumber
  #define BuildNumber "0"
#endif
#ifndef Commit
  #define Commit "unknown"
#endif
#ifndef Edition
  #error Edition 未定义（normal | es | zh）
#endif

#if Edition == "normal"
  #define DisplayName "Chatly"
  #define Aumid "com.redcode.chatly"
#elif Edition == "es"
  #define DisplayName "Chatly ES"
  #define Aumid "com.redcode.chatly.es"
#elif Edition == "zh"
  #define DisplayName "Chatly 中文特供版"
  #define Aumid "com.redcode.chatly.zh"
#else
  #error Edition 只能是 normal、es 或 zh
#endif

#define AppExe "Chatly.exe"

[Setup]
; AppId 一经发布不可更改：它决定「升级覆盖」和「卸载项」识别的是同一个应用（与 Flutter 版相同）。
AppId={{5D0B7C0E-6F0C-4B6E-9D5B-8A1E3C2F7A41}
AppName={#DisplayName}
AppVersion={#AppVersion}
AppVerName={#DisplayName} {#AppVersion}
AppPublisher=Chatly
VersionInfoVersion={#AppVersion}.{#BuildNumber}
VersionInfoProductName={#DisplayName}
VersionInfoDescription={#DisplayName} 安装程序（edition={#Edition}，提交 {#Commit}）
; 按当前用户安装：默认 %LOCALAPPDATA%\Programs\Chatly，不需要管理员权限（与 Flutter 版同一目录，覆盖升级）。
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
DefaultDirName={autopf}\Chatly
DefaultGroupName={#DisplayName}
DisableProgramGroupPage=yes
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#DisplayName}
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename={#OutputName}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
SetupIconFile={#SourceDir}\assets\app_icon.ico
; 运行中的实例会占用文件：升级时让安装器提示关闭，而不是装一半。
CloseApplications=yes
RestartApplications=no

[Languages]
; 语言文件随仓库放在 languages\（打包机的 Inno 目录不一定带这些翻译），package.sh 会一并上传到 .iss 同级。
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "chinesesimplified"; MessagesFile: "languages\ChineseSimplified.isl"
Name: "spanish"; MessagesFile: "languages\Spanish.isl"
Name: "french"; MessagesFile: "languages\French.isl"
Name: "japanese"; MessagesFile: "languages\Japanese.isl"
Name: "vietnamese"; MessagesFile: "languages\Vietnamese.isl"
Name: "hindi"; MessagesFile: "languages\Hindi.isl"
Name: "brazilianportuguese"; MessagesFile: "languages\BrazilianPortuguese.isl"
Name: "indonesian"; MessagesFile: "languages\Indonesian.isl"
Name: "russian"; MessagesFile: "languages\Russian.isl"

[CustomMessages]
english.DesktopIcon=Create a desktop shortcut
english.LaunchApp=Launch {#DisplayName}
english.DeleteUserData=Also delete local data (remembered accounts, caches)?
chinesesimplified.DesktopIcon=创建桌面快捷方式
chinesesimplified.LaunchApp=启动 {#DisplayName}
chinesesimplified.DeleteUserData=同时删除本地数据（记住的账号、缓存）？
spanish.DesktopIcon=Crear un acceso directo en el escritorio
spanish.LaunchApp=Abrir {#DisplayName}
spanish.DeleteUserData=¿Eliminar también los datos locales (cuentas recordadas, caché)?
french.DesktopIcon=Créer un raccourci sur le Bureau
french.LaunchApp=Lancer {#DisplayName}
french.DeleteUserData=Supprimer aussi les données locales (comptes mémorisés, caches) ?
japanese.DesktopIcon=デスクトップにショートカットを作成する
japanese.LaunchApp={#DisplayName} を起動する
japanese.DeleteUserData=ローカルデータ（保存済みアカウント、キャッシュ）も削除しますか？
vietnamese.DesktopIcon=Tạo lối tắt trên màn hình nền
vietnamese.LaunchApp=Mở {#DisplayName}
vietnamese.DeleteUserData=Xóa luôn dữ liệu cục bộ (tài khoản đã lưu, bộ nhớ đệm)?
hindi.DesktopIcon=डेस्कटॉप शॉर्टकट बनाएँ
hindi.LaunchApp={#DisplayName} खोलें
hindi.DeleteUserData=स्थानीय डेटा (याद रखे गए खाते, कैश) भी हटाएँ?
brazilianportuguese.DesktopIcon=Criar um atalho na área de trabalho
brazilianportuguese.LaunchApp=Abrir {#DisplayName}
brazilianportuguese.DeleteUserData=Excluir também os dados locais (contas lembradas, cache)?
indonesian.DesktopIcon=Buat pintasan di desktop
indonesian.LaunchApp=Buka {#DisplayName}
indonesian.DeleteUserData=Hapus juga data lokal (akun tersimpan, cache)?
russian.DesktopIcon=Создать ярлык на рабочем столе
russian.LaunchApp=Запустить {#DisplayName}
russian.DeleteUserData=Также удалить локальные данные (сохранённые учётные записи, кеш)?

[Tasks]
Name: "desktopicon"; Description: "{cm:DesktopIcon}"; Flags: unchecked

[InstallDelete]
; 覆盖 Flutter 版（同一 AppId、同一目录）：删掉 Flutter 运行时与随包资源，CUI 版不带任何 DLL，也没有 data 目录。
; 只在目录里确有 Flutter 版的标志文件（flutter_windows.dll）时才删：用户自选的安装目录里可能有别的程序的 DLL 与 data。
; 用户数据在 %APPDATA%\com.redcode\Chatly，不在这里，不受影响。
Type: files; Name: "{app}\*.dll"; Check: FlutterInstallPresent
Type: filesandordirs; Name: "{app}\data"; Check: FlutterInstallPresent
; 换版本覆盖安装时，删掉其他版本名字的快捷方式（AUMID 不同）
#if Edition != "normal"
Type: files; Name: "{autoprograms}\Chatly.lnk"
Type: files; Name: "{autodesktop}\Chatly.lnk"
#endif
#if Edition != "es"
Type: files; Name: "{autoprograms}\Chatly ES.lnk"
Type: files; Name: "{autodesktop}\Chatly ES.lnk"
#endif
#if Edition != "zh"
Type: files; Name: "{autoprograms}\Chatly 中文特供版.lnk"
Type: files; Name: "{autodesktop}\Chatly 中文特供版.lnk"
#endif

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
; AppUserModelID 与程序运行时 SetCurrentProcessExplicitAppUserModelID 一致：任务栏分组与 Toast 归属同一应用（T052）
Name: "{autoprograms}\{#DisplayName}"; Filename: "{app}\{#AppExe}"; AppUserModelID: "{#Aumid}"
Name: "{autodesktop}\{#DisplayName}"; Filename: "{app}\{#AppExe}"; AppUserModelID: "{#Aumid}"; Tasks: desktopicon

[Run]
; runasoriginaluser：选“为所有用户安装”走管理员提权时，结束页勾选“启动”也要以点安装包的原用户启动，
; 否则 Chatly 会带管理员权限运行（拖放被 UIPI 拦、%APPDATA% 变成别的管理员账号、与普通权限实例互相看不见）。
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchApp}"; Flags: nowait postinstall skipifsilent runasoriginaluser
; 应用内更新以静默方式调用安装包时传 /RELAUNCH=1：安装完成后重新打开应用（022 T050 安装流程）。
Filename: "{app}\{#AppExe}"; Flags: nowait runasoriginaluser; Check: RelaunchRequested

[UninstallDelete]
Type: dirifempty; Name: "{app}"

[Code]
// 目录里有 Flutter 版的运行时才算“覆盖 Flutter 版”（CUI 版不带 DLL；别的程序的目录没有这个文件）
// InstallDelete 的条目会依次判断：第一条删掉 *.dll 时标志文件也没了，所以只判断一次并记住结果
var
  FlutterChecked, FlutterFound: Boolean;

function FlutterInstallPresent(): Boolean;
begin
  if not FlutterChecked then
  begin
    FlutterFound := FileExists(ExpandConstant('{app}\flutter_windows.dll'));
    FlutterChecked := True;
  end;
  Result := FlutterFound;
end;

// 静默安装（应用内更新）才自动重开；交互安装由结束页的“启动”勾选项负责，两者同时执行会启动两次
function RelaunchRequested(): Boolean;
begin
  Result := (ExpandConstant('{param:RELAUNCH|0}') = '1') and WizardSilent;
end;

// CUI 版数据目录（desktop/core/src/datadir.c）；Flutter 版数据在其上一级，不动。
function DataDir(): String;
begin
  Result := ExpandConstant('{userappdata}') + '\com.redcode\Chatly\cui';
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  // 卸载默认保留账号等本地数据（重装后还在）；交互卸载时才询问是否一并删除。静默卸载（/VERYSILENT）不问、不删。
  // 管理员模式安装的卸载是提权运行的，{userappdata} 可能是另一个管理员账户的目录，不能在这里删用户数据。
  if (CurUninstallStep = usPostUninstall) and (not UninstallSilent) and (not IsAdminInstallMode) then
    if DirExists(DataDir()) then
      if MsgBox(CustomMessage('DeleteUserData'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2) = IDYES then
        DelTree(DataDir(), True, True, True);
end;
