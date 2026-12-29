<#
  Chatly CUI 桌面端安装包验收（022 T062）：在 Windows 机器上（经 ssh，会话 0，不开任何窗口）
  静默安装 → 核对文件落位、exe 版本信息、卸载项、开始菜单快捷方式的 AUMID → 静默卸载 → 核对卸载干净。
  由 verify-install.sh 上传并调用；只动本脚本自己装的东西：安装目录在 -TestDir 下，快捷方式与卸载项按本次版本名字精确匹配。
  前置：机器上不能已经装着 Chatly（同一 AppId），否则拒绝运行，不覆盖别人的安装。
  输出每项 "OK|FAIL <项目>"，最后 "RESULT=PASS|FAIL"。
#>
param(
  [Parameter(Mandatory = $true)][string]$Setup,
  [Parameter(Mandatory = $true)][string]$TestDir,
  [Parameter(Mandatory = $true)][ValidateSet('normal', 'es', 'zh')][string]$Edition,
  [Parameter(Mandatory = $true)][string]$Version
)
$ErrorActionPreference = 'Stop'
$fail = 0
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Output "OK   $what" } else { Write-Output "FAIL $what"; $script:fail++ }
}
# 与 src/edition.c、chatly.iss 同一张表（脚本以 UTF-8 BOM 保存，中文不经命令行传）
switch ($Edition) {
  'normal' { $display = 'Chatly'; $aumid = 'com.redcode.chatly' }
  'es' { $display = 'Chatly ES'; $aumid = 'com.redcode.chatly.es' }
  'zh' { $display = 'Chatly 中文特供版'; $aumid = 'com.redcode.chatly.zh' }
}
$appId = '{5D0B7C0E-6F0C-4B6E-9D5B-8A1E3C2F7A41}_is1'
$uninstKey = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$appId"
$programs = [Environment]::GetFolderPath('Programs')
$lnk = Join-Path $programs "$display.lnk"
$appDir = Join-Path $TestDir 'app'

if ((Test-Path $uninstKey) -or (Test-Path "HKLM:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$appId")) {
  Write-Output 'FAIL 机器上已安装 Chatly（同一 AppId），不覆盖别人的安装'
  Write-Output 'RESULT=FAIL'
  exit 1
}

# ---- 覆盖安装保护：目录里是别的程序（没有 flutter_windows.dll）时，同名 DLL 与 data 目录不能被删（T062 复核） ----
New-Item -ItemType Directory -Force -Path (Join-Path $appDir 'data') | Out-Null
Set-Content -LiteralPath (Join-Path $appDir 'other.dll') -Value 'x'
Set-Content -LiteralPath (Join-Path $appDir 'data\keep.txt') -Value 'x'

# ---- 安装 ----
$p = Start-Process -FilePath $Setup -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', "/DIR=$appDir", "/LOG=$TestDir\install.log" -Wait -PassThru
Check ($p.ExitCode -eq 0) "静默安装退出码 $($p.ExitCode)"
$exe = Join-Path $appDir 'Chatly.exe'
Check (Test-Path $exe) '文件落位 Chatly.exe'
Check (Test-Path (Join-Path $appDir 'assets\app_icon.ico')) '文件落位 assets\app_icon.ico'
Check (Test-Path (Join-Path $appDir 'assets\emoji_anim\index.txt')) '文件落位 assets\emoji_anim\index.txt'
Check (Test-Path (Join-Path $appDir 'unins000.exe')) '卸载程序 unins000.exe'
Check ((Test-Path (Join-Path $appDir 'other.dll')) -and (Test-Path (Join-Path $appDir 'data\keep.txt'))) '非 Flutter 目录：别的程序的 DLL 与 data 没被删'
Remove-Item -LiteralPath (Join-Path $appDir 'other.dll') -Force
Remove-Item -LiteralPath (Join-Path $appDir 'data') -Recurse -Force
Check (-not (Get-ChildItem $appDir -Filter '*.dll' -ErrorAction SilentlyContinue)) '安装目录没有 DLL'
# 覆盖 Flutter 版：有 flutter_windows.dll 的目录再装一次，Flutter 的 DLL 与 data 要清掉
Set-Content -LiteralPath (Join-Path $appDir 'flutter_windows.dll') -Value 'x'
Set-Content -LiteralPath (Join-Path $appDir 'old_plugin.dll') -Value 'x'
New-Item -ItemType Directory -Force -Path (Join-Path $appDir 'data\flutter_assets') | Out-Null
$p2 = Start-Process -FilePath $Setup -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', "/DIR=$appDir", "/LOG=$TestDir\install2.log" -Wait -PassThru
Check ($p2.ExitCode -eq 0) "覆盖安装退出码 $($p2.ExitCode)"
Check ((-not (Get-ChildItem $appDir -Filter '*.dll' -ErrorAction SilentlyContinue)) -and (-not (Test-Path (Join-Path $appDir 'data')))) 'Flutter 目录：覆盖安装清掉 DLL 与 data'
Check (Test-Path $exe) '覆盖安装后 Chatly.exe 仍在'
if (Test-Path $exe) {
  $vi = (Get-Item $exe).VersionInfo
  Check ($vi.ProductName -eq $display) "版本信息 ProductName=$($vi.ProductName)"
  Check ($vi.ProductVersion -eq $Version) "版本信息 ProductVersion=$($vi.ProductVersion)"
  Check ($vi.Comments -eq "edition=$Edition") "版本信息 Comments=$($vi.Comments)"
  # exe 里的图标资源个数（ExtractIconEx 传 -1）：没有图标资源时为 0（ExtractAssociatedIcon 会回落到系统默认图标，不能用来判断）
  Add-Type -Namespace ChatlyVerify -Name Shell -MemberDefinition '[DllImport("shell32.dll", CharSet = CharSet.Unicode)] public static extern uint ExtractIconExW(string f, int i, IntPtr[] l, IntPtr[] s, uint n);'
  $icons = [ChatlyVerify.Shell]::ExtractIconExW($exe, -1, $null, $null, 0)
  Check ($icons -ge 1) "exe 图标资源 $icons 个"
  $sysIcons = [ChatlyVerify.Shell]::ExtractIconExW((Join-Path $TestDir 'setup.exe'), -1, $null, $null, 0)
  Check ($sysIcons -ge 1) "安装包图标资源 $sysIcons 个"
}
$reg = Get-ItemProperty $uninstKey -ErrorAction SilentlyContinue
Check ($null -ne $reg) '卸载项已登记（HKCU）'
if ($reg) {
  Check ($reg.DisplayName -eq $display) "卸载项 DisplayName=$($reg.DisplayName)"
  Check ($reg.DisplayVersion -eq $Version) "卸载项 DisplayVersion=$($reg.DisplayVersion)"
}
Check (Test-Path -LiteralPath $lnk) "开始菜单快捷方式 $lnk"
if (Test-Path -LiteralPath $lnk) {
  $sh = New-Object -ComObject Shell.Application
  $item = $sh.Namespace($programs).ParseName("$display.lnk")
  $id = $item.ExtendedProperty('System.AppUserModel.ID')
  Check ($id -eq $aumid) "快捷方式 AUMID=$id"
  # 运行时 AUMID：安装好的 Chatly.exe --version（不开窗口）打印的 aumid= 须与快捷方式一致
  $vout = Join-Path $TestDir 'version.out'
  $vp = Start-Process -FilePath $exe -ArgumentList '--version' -NoNewWindow -Wait -PassThru -RedirectStandardOutput $vout
  $rt = (Get-Content -Encoding UTF8 $vout | Where-Object { $_ -like 'aumid=*' }) -replace '^aumid=', ''
  Check (($vp.ExitCode -eq 0) -and ($rt -eq $id)) "运行时 AUMID=$rt 与快捷方式一致"
  $ws = New-Object -ComObject WScript.Shell
  $target = $ws.CreateShortcut($lnk).TargetPath
  Check ($target -eq $exe) "快捷方式目标=$target"
}

# ---- 卸载 ----
if ($reg -and $reg.UninstallString) {
  $un = Join-Path $appDir 'unins000.exe'
  $p = Start-Process -FilePath $un -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART' -Wait -PassThru
  Check ($p.ExitCode -eq 0) "静默卸载退出码 $($p.ExitCode)"
  # 卸载程序会把自己复制到临时目录再运行：等安装目录消失
  for ($i = 0; $i -lt 60 -and (Test-Path $appDir); $i++) { Start-Sleep -Milliseconds 500 }
}
Check (-not (Test-Path $appDir)) '卸载后安装目录已删除'
Check (-not (Test-Path -LiteralPath $lnk)) '卸载后快捷方式已删除'
Check (-not (Test-Path $uninstKey)) '卸载后卸载项已删除'
Check (-not (Get-ItemProperty "HKCU:\Software\Classes\AppUserModelId\$aumid" -ErrorAction SilentlyContinue)) '没有残留 AUMID 注册项（安装器不写，程序登录后才写）'

if ($fail -eq 0) { Write-Output 'RESULT=PASS' } else { Write-Output "RESULT=FAIL ($fail)" }
