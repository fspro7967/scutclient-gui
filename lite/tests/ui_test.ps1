# SPDX-License-Identifier: AGPL-3.0-or-later
# 在 Windows 上操作真实界面并截图。需要管理员权限和交互桌面。会改动 %APPDATA%\scutclient\scutclient-lite.ini
param([Parameter(Mandatory)][string]$Exe, [string]$Mock, [string]$Out = 'shots')
$ErrorActionPreference = 'Stop'
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -AssemblyName System.Drawing
Add-Type -ReferencedAssemblies System.Drawing @'
using System; using System.Drawing; using System.Runtime.InteropServices; using System.Text;
public static class Win {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr h, int id);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW")]
    public static extern IntPtr SendText(IntPtr h, uint m, IntPtr w, string s);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "SendMessageW")]
    public static extern IntPtr GetText(IntPtr h, uint m, IntPtr w, StringBuilder s);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string cls, string title);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr h);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);
    public delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] public static extern bool EnumChildWindows(IntPtr h, EnumProc p, IntPtr l);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr h);
    [DllImport("user32.dll")] public static extern IntPtr GetParent(IntPtr h);
    public static IntPtr Find(IntPtr root, int id) {
        IntPtr found = IntPtr.Zero;
        EnumChildWindows(root, (h, l) => { if (GetDlgCtrlID(h) != id) return true; found = h; return false; }, IntPtr.Zero);
        return found;
    }
    public static string Text(IntPtr h) {
        int n = (int)SendMessage(h, 0x000E, IntPtr.Zero, IntPtr.Zero);
        var s = new StringBuilder(n + 1);
        GetText(h, 0x000D, (IntPtr)(n + 1), s);
        return s.ToString();
    }
    public static void Shot(IntPtr h, string path) {
        RECT r; GetWindowRect(h, out r);
        using (var b = new Bitmap(r.R - r.L, r.B - r.T)) {
            using (var g = Graphics.FromImage(b)) { var dc = g.GetHdc(); PrintWindow(h, dc, 2); g.ReleaseHdc(dc); }
            b.Save(path);
        }
    }
}
'@

$IDs = @{ Tab = 200; Connect = 210; Disconnect = 211; User = 220; Password = 221; Remember = 222; Server = 230; Dns = 231; Host = 232; Level = 240; Log = 241 }
$ini = Join-Path $env:APPDATA 'scutclient\scutclient-lite.ini'
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$Exe = (Resolve-Path $Exe).Path
if ($Mock) { $Mock = (Resolve-Path $Mock).Path }
$script:failed = 0

function Check($name, $ok) {
    if ($ok) { "ok   $name" } else { "FAIL $name"; $script:failed++ }
}
function WaitFor([scriptblock]$cond, $secs = 10) {
    $end = (Get-Date).AddSeconds($secs)
    while ((Get-Date) -lt $end) { if (& $cond) { return $true }; Start-Sleep -Milliseconds 200 }
    return $false
}
function Start-App($path = $Exe) {
    $script:proc = Start-Process $path -PassThru
    if (-not (WaitFor { $script:proc.Refresh(); $script:proc.MainWindowHandle -ne 0 })) { throw 'no window' }
    $script:main = $script:proc.MainWindowHandle
    Start-Sleep -Milliseconds 300
}
function Ctl($name) { [Win]::Find($script:main, $IDs[$name]) }
function SetText($name, $text) { [void][Win]::SendText((Ctl $name), 0x000C, 0, $text) }
function Click($name) { [void][Win]::PostMessage((Ctl $name), 0x00F5, 0, 0); Start-Sleep -Milliseconds 400 }
# 与用户用键盘操作一样：Home 回到第一页，再按右方向键
function Page($i) {
    $tab = Ctl Tab
    foreach ($key in @(0x24) + @(0x27) * $i) { [void][Win]::PostMessage($tab, 0x0100, $key, 0) }
    Start-Sleep -Milliseconds 400
}
function SetLevel($i) {
    $level = Ctl Level
    [void][Win]::SendMessage($level, 0x014E, $i, 0) # CB_SETCURSEL 不发通知，补发 CBN_SELCHANGE
    [void][Win]::SendMessage([Win]::GetParent($level), 0x0111, (0x10000 -bor 240), $level)
    Start-Sleep -Milliseconds 300
    return [Win]::Text((Ctl Log))
}
function Shot($name) { [Win]::Shot($script:main, (Join-Path $Out "$name.png")) }
# 关闭提示框并返回其中的文字
function Dismiss {
    $script:box = [IntPtr]::Zero
    if (-not (WaitFor { $script:box = [Win]::FindWindow('#32770', 'scutclient 轻量版'); $script:box -ne 0 } 5)) { return '' }
    $text = [Win]::Text([Win]::GetDlgItem($script:box, 0xFFFF))
    [void][Win]::PostMessage($script:box, 0x0010, 0, 0)
    Start-Sleep -Milliseconds 400
    return $text
}

Remove-Item $ini -ErrorAction SilentlyContinue
Start-App
'-- pages'
foreach ($p in @(0, 'connect', 'Connect'), @(1, 'account', 'User'), @(2, 'network', 'Server'), @(3, 'log', 'Log'), @(4, 'about', 'Tab')) {
    Page $p[0]; Shot "$($p[0])-$($p[1])"
    Check "page $($p[1]) visible" ([Win]::IsWindowVisible((Ctl $p[2])))
}
Check 'default server' ([Win]::Text((Ctl Server)) -eq '202.38.210.131')
Check 'default hostname' ([Win]::Text((Ctl Host)) -eq $env:COMPUTERNAME)
Check 'disconnect disabled' (-not [Win]::IsWindowEnabled((Ctl Disconnect)))

'-- validation'
Page 0
Click Connect
Check 'asks for username' ((Dismiss) -match '学号')
SetText User '202130001234'
Click Connect
Check 'asks for password' ((Dismiss) -match '密码')
SetText Password 'p@ss 密码 x'
SetText Server '1.2.3'
Click Connect
Check 'rejects bad server' ((Dismiss) -match '认证服务器')
SetText Server '202.38.210.131'

'-- password storage'
$saved = Get-Content $ini -Raw
Check 'encrypted password saved' ($saved -match '(?m)^Password=[0-9a-f]{100,}\r?$')
Check 'no plain password' ($saved -notmatch 'p@ss')
[void][Win]::PostMessage($script:main, 0x0010, 0, 0)
Check 'closes' ($script:proc.WaitForExit(8000))
Start-App
Check 'username restored' ([Win]::Text((Ctl User)) -eq '202130001234')
Page 1; Shot '1-account-filled'

'-- single instance'
$second = Start-Process $Exe -PassThru
Check 'second instance exits' ($second.WaitForExit(5000))

'-- connect (no campus switch here, must end up waiting to retry)'
Page 0
Click Connect
Check 'password was decrypted' ((Get-Process -Id $script:proc.Id) -and [Win]::IsWindowEnabled((Ctl Disconnect)))
Shot '0-connecting'
Check 'retry scheduled' (WaitFor { [Win]::Text((Ctl Log)) -match '将于 \d\d:\d\d:\d\d 重试' } 60)
Start-Sleep -Milliseconds 500
Shot '0-waiting'
Page 3; Shot '3-log-info'
Check 'error level hides info lines' ((SetLevel 0) -notmatch '\]\[INF')
Check 'info level brings them back' ((SetLevel 1) -match '\]\[INF')
$trace = SetLevel 3
Shot '3-log-trace'
'log:'; $trace
Check 'a backend was started' ($trace -match '使用网卡')
Check 'trace level shows packets' ($trace -match '\]\[TRACE\]')
Check 'password not in log' ($trace -notmatch 'p@ss')
Page 0
# 焦点在按钮上时按回车
[void][Win]::SendMessage([Win]::GetParent((Ctl Disconnect)), 0x0028, (Ctl Disconnect), 1)
[void][Win]::PostMessage((Ctl Disconnect), 0x0100, 0x0D, 0)
Check 'Enter on the button disconnects' (WaitFor { -not [Win]::IsWindowEnabled((Ctl Disconnect)) } 12)

'-- connect, then close while the backend runs'
Click Connect
[void][Win]::PostMessage($script:main, 0x0010, 0, 0)
$box = [IntPtr]::Zero
Check 'asks before closing' (WaitFor { $script:box = [Win]::FindWindow('#32770', 'scutclient 轻量版'); $script:box -ne 0 } 5)
Check 'the question is about closing' ([Win]::Text([Win]::GetDlgItem($script:box, 0xFFFF)) -match '关闭程序会断开')
[void][Win]::PostMessage($script:box, 0x0111, 6, 0)
Check 'closes after confirming' ($script:proc.WaitForExit(10000))
Check 'no backend left behind' (WaitFor { -not (Get-Process scutclient-lite -ErrorAction SilentlyContinue) } 10)

'-- forgetting the password'
Start-App
Page 1
Click Remember
Check 'password removed from file' ((Get-Content $ini -Raw) -notmatch '(?m)^Password=')
[void][Win]::PostMessage($script:main, 0x0010, 0, 0)
Check 'closes again' ($script:proc.WaitForExit(8000))

# 模拟后端：学号决定它的表现，见 mock_backend.c
function Log { [Win]::Text((Ctl Log)) }
function Connect-As($user) { SetText User $user; SetText Password 'x'; Click Connect }
if ($Mock) {
    '-- mock: online'
    Start-App $Mock
    Connect-As 'online'
    Check 'goes online' (WaitFor { (Log) -match '已上线' } 10)
    Shot 'mock-online-checking'
    Check 'decodes GBK and UTF-8 text' ((WaitFor { (Log) -match 'UTF-8 欢迎' } 5) -and ((Log) -match 'GBK 欢迎'))
    Check 'reports the internet' (WaitFor { (Log) -match '外网正常|外网不通' } 45)
    Start-Sleep -Milliseconds 1500
    Shot 'mock-online-result'
    (Log) -split "`r`n" | Select-String 'GUI'
    Check 'ping result does not drop the connection' ((Log) -notmatch '重试')
    Click Disconnect
    Check 'logs off' (WaitFor { (Log) -match '已断开' } 10)

    '-- mock: dropped right after login'
    Connect-As 'drop'
    Check 'retries after a drop' (WaitFor { (Log) -match '连接中断，将于' } 20)
    Shot 'mock-dropped'
    '-- mock: 连接 while waiting, with a mistake, then corrected'
    SetText Server '1.2.3'; Click Connect
    Check 'mistake is rejected' ((Dismiss) -match '认证服务器')
    SetText Server '202.38.210.131'

    '-- mock: wrong password'
    Connect-As 'badpass'
    Check 'stops on a wrong password' (WaitFor { (Log) -match '学号或密码错误，已停止重试' } 10)
    Check 'can connect again' ([Win]::IsWindowEnabled((Ctl Connect)) -and -not [Win]::IsWindowEnabled((Ctl Disconnect)))
    Page 0; Shot 'mock-badpass'
    '-- mock: longest reason'
    Connect-As 'arrears'
    Check 'keeps retrying' (WaitFor { (Log) -match '账号可能已欠费或过期，将于' } 10)
    Start-Sleep -Milliseconds 300
    Shot 'mock-arrears'

    '-- mock: UI killed, backend must log off by itself'
    Connect-As 'online'
    Check 'online again' (WaitFor { ([regex]::Matches((Log), '已上线')).Count -ge 3 } 10)
    $backend = Get-Process scutclient-lite-mock | Where-Object Id -ne $script:proc.Id
    Check 'one backend process' (@($backend).Count -eq 1)
    Stop-Process -Id $script:proc.Id -Force
    Check 'backend exits' ($backend.WaitForExit(8000))
}
"$script:failed failed"
exit [int]($script:failed -gt 0)
