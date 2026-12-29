# PowerShell 7. A live stream requires a packaged runtime and an interactive Windows desktop.
param(
    [Parameter(Mandatory)][string]$Executable,
    [string]$Preparer,
    [string]$Creator,
    [string]$InstalledRunner,
    [switch]$Access,
    [switch]$Stream,
    [switch]$Shortcut,
    [switch]$Multiple,
    [switch]$Screens,
    [switch]$Combined,
    [string]$Monitor,
    # Host and Viewer, plus the bits of other features. tests/Test-Roles.ps1 covers PCs without these two.
    [int]$Selection = 768
)
if ($Monitor -and (!$Stream -or $Shortcut -or $Multiple -or $Screens)) { throw 'Use -Monitor with plain -Stream' }
if ($Combined -and (!$Screens -or !($Selection -band 8))) { throw 'Use -Combined with -Screens and Multiple screens' }
if ($Screens -and (!$Stream -or ($Shortcut -and !$Combined) -or $Multiple -or $Access)) { throw 'Use -Screens with -Stream alone' }
if ($Multiple -and (!$Stream -or $Shortcut -or $Access)) { throw 'Use -Multiple with -Stream alone' }
if ($Shortcut -and !$Stream) { throw 'The emergency shortcut needs a live stream' }
if ($InstalledRunner -and ($Preparer -or !$Creator -or !$Stream)) {
    throw 'Use -InstalledRunner with -Creator and -Stream instead of -Preparer'
}
$packaged = $Preparer -or $InstalledRunner
if ($Stream -and !$packaged) { throw 'Live tests require a fresh household package' }
$ErrorActionPreference = 'Stop'
$exe = (Resolve-Path -LiteralPath $Executable).Path
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-home-')
# A settings file from elsewhere must not reach the OpenSSL of the service, the host or the viewer.
$previousConfig = $env:OPENSSL_CONF
$env:OPENSSL_CONF = "$PSScriptRoot/core/foreign-openssl.cnf"
$children = [Collections.Generic.List[Diagnostics.Process]]::new()
. "$PSScriptRoot/TestPc.ps1" -ReplySeconds 8
# A PC joins a Hive with a program of its own, before anything is installed. One that was removed asks its service.
function Start-TestService($binary, $profile, $listen, $search, $enroll = $null, [switch]$Rejoin, [string]$Address = '127.0.0.1') {
    $action = if ($enroll -and !$Rejoin) { 'enroll',$profile,$enroll } else { 'run',$profile }
    $proc = Start-TestProgram $binary ($action + @($Address,'0',$listen,$search))
    if ($Rejoin -and (Invoke-LocalRequest $proc @{op='enroll';file=$enroll}).purpose -cne 'rejoin') { throw 'Rejoin unavailable' }
    return $proc
}
function Invoke-LocalRequest($proc, $command) { Send $proc $command }
function Wait-TestPeer($proc) {
    $until = [datetime]::UtcNow.AddSeconds(20)
    do {
        $state = Invoke-LocalRequest $proc @{op='status'}
        if ($state.active -and $state.computers.Count -eq 1 -and $state.computers[0].online) { return $state }
        Start-Sleep -Milliseconds 250
    } while ([datetime]::UtcNow -lt $until)
    throw 'No authenticated peer'
}
function Wait-StreamResult($proc, [scriptblock]$checkWindow = $null) {
    $until = [datetime]::UtcNow.AddSeconds(95)
    do {
        $state = Invoke-LocalRequest $proc @{op='status'}
        if ($checkWindow) { & $checkWindow }
        if ($state.playing -or $state.error) { return $state }
        # A warm viewer can show its first frame between two normal status polls.
        Start-Sleep -Milliseconds ($checkWindow ? 15 : 150)
    } while ([datetime]::UtcNow -lt $until)
    throw 'No stream result'
}
function Initialize-PictureTest {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class PictureTest {
    [DllImport("dwmapi")] static extern int DwmGetWindowAttribute(IntPtr h, int attribute, out int value, int size);
    public static bool Hidden(IntPtr h) => DwmGetWindowAttribute(h, 14, out var value, 4) == 0 && value != 0;
}
'@
}
# An empty viewer once flashed black over the launcher. It may only become visible together with its picture.
$checkPicture = {
    foreach ($view in Get-Process -Name ChubbyLight -ErrorAction SilentlyContinue) {
        if (!$view.Path -or !$view.Path.StartsWith($folder.FullName) -or $view.MainWindowHandle -eq [IntPtr]::Zero) { continue }
        if ([PictureTest]::Hidden($view.MainWindowHandle)) { $script:hiddenViewer = $true; continue }
        Start-Sleep -Milliseconds 200
        if (!(Invoke-LocalRequest $sender @{op='status'}).playing) { throw 'Viewer visible before its first picture' }
    }
}
function Wait-AccessState($proc, $condition, $seconds = 15) {
    $until = [datetime]::UtcNow.AddSeconds($seconds)
    do {
        $state = Invoke-LocalRequest $proc @{op='status'}
        if (& $condition $state) { return $state }
        Start-Sleep -Milliseconds 150
    } while ([datetime]::UtcNow -lt $until)
    throw "Unexpected access state (challenge=$($state.challenge), error=$($state.error))"
}
function Set-TestRule($proc, $id, $rule, $password = '') {
    if (!(Invoke-LocalRequest $proc @{op='setRule';id=$id;rule=$rule;password=$password}).ok) {
        throw "Cannot set $rule rule"
    }
}
function Send-TestCredential($proc, $state, $value) {
    $answer = @{op='credential';attempt=$state.attempt;challenge=$state.challenge;value=$value}
    if (!(Invoke-LocalRequest $proc $answer).ok) { throw 'Could not send credential' }
}
function Stop-TestService($proc) {
    $proc.StandardInput.Close()
    if (!$proc.WaitForExit(10000) -or $proc.ExitCode) { throw 'Service did not close cleanly' }
}
function Invoke-Management($proc, $command) {
    $command.revision = (Invoke-LocalRequest $proc @{op='status'}).hive.revision
    Invoke-LocalRequest $proc @{op='manage';command=$command}
}
function Initialize-ShortcutTest {
    # Only the disposable loopback viewer receives these messages. Never use global SendKeys.
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class ShortcutTest {
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint id);
    [DllImport("user32")] static extern bool PostMessageW(IntPtr h, uint msg, IntPtr vk, IntPtr data);
    [DllImport("user32")] public static extern bool IsIconic(IntPtr h);
    [DllImport("user32")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32")] public static extern bool ShowWindowAsync(IntPtr h, int command);
    [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)]
    struct Display {
        public int size;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=32)] public string name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=128)] public string description;
        public int flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=128)] public string path;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst=128)] public string key;
    }
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern bool EnumDisplayDevices(string device, int i, ref Display display, int flags);
    [DllImport("user32")] static extern IntPtr GetWindow(IntPtr hwnd, uint command);
    [DllImport("user32")] static extern bool GetWindowRect(IntPtr hwnd, out Rect bounds);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr hwnd);
    struct Rect { public int left,top,right,bottom; }
    struct MonitorInfo { public int size; public Rect bounds, work; public int flags; }
    [DllImport("user32")] static extern IntPtr MonitorFromWindow(IntPtr h, uint flags);
    [DllImport("user32")] static extern bool GetMonitorInfoW(IntPtr monitor, ref MonitorInfo info);
    public static void CheckWindowMode(IntPtr h, bool fullscreen) {
        var monitor = new MonitorInfo { size = Marshal.SizeOf<MonitorInfo>() };
        if (!IsWindowVisible(h) || IsIconic(h) || !GetWindowRect(h, out var bounds) ||
            !GetMonitorInfoW(MonitorFromWindow(h,0), ref monitor))
            throw new InvalidOperationException("Missing viewer window");
        bool caption = (GetWindowLongW(h,-16) & 0x00C00000) != 0;
        if (fullscreen ? caption || !bounds.Equals(monitor.bounds) : !caption)
            throw new InvalidOperationException("Wrong viewer mode, expected " + (fullscreen ? "fullscreen" : "windowed"));
    }
    public static bool Tiled(IntPtr frame, int a, int b) {
        if (frame == IntPtr.Zero || GetWindowThreadProcessId(frame, out var pid) == 0 || pid != a) return false;
        Rect first = default, second = default;
        for (var child=GetWindow(frame,5); child!=IntPtr.Zero; child=GetWindow(child,2)) {
            if (!IsWindowVisible(child) || !GetWindowRect(child,out var rect)) continue;
            GetWindowThreadProcessId(child,out pid);
            if (pid==a) first=rect;
            if (pid==b) second=rect;
        }
        return first.right > first.left && second.right > second.left &&
            first.bottom > first.top && second.bottom > second.top &&
            ((Math.Abs(first.right-second.left)<=1 && first.top==second.top && first.bottom==second.bottom) ||
             (Math.Abs(first.bottom-second.top)<=1 && first.left==second.left && first.right==second.right));
    }
    public static string Monitor(string device, bool host = false) {
        var info = new Display { size = Marshal.SizeOf<Display>() };
        for (int i=0; EnumDisplayDevices(device, i, ref info, 1); i++)
            if ((info.flags & 1) != 0 && !String.IsNullOrEmpty(info.path))
                return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData((host ? System.Text.Encoding.Unicode : System.Text.Encoding.UTF8).GetBytes(info.path))).ToLowerInvariant();
        return device;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct Focus {
        public int size, flags;
        public IntPtr active, focus, capture, menu, move, caret;
        public Rect bounds;
    }
    [DllImport("user32")] static extern bool GetGUIThreadInfo(uint id, ref Focus focus);
    [DllImport("user32")] static extern bool IsZoomed(IntPtr h);
    [DllImport("user32")] static extern int GetWindowLongW(IntPtr h, int index);
    public static bool HideFromSecondTile(IntPtr frame, uint pid) {
        Console.WriteLine("Click second tile in test viewer " + frame);
        for (int i=0; i<1200; ++i) {
            var state = new Focus { size=Marshal.SizeOf<Focus>() };
            if (GetForegroundWindow()==frame && GetGUIThreadInfo(0, ref state) && state.active==frame &&
                GetWindowThreadProcessId(state.focus,out var current) != 0 && current==pid)
            {
                Console.WriteLine("PASS second tile owns keyboard focus");
                return Send(state.focus, pid, false, frame);
            }
            System.Threading.Thread.Sleep(50);
        }
        return false;
    }
    public static void CheckFullscreen(IntPtr frame, uint pid) {
        if (GetWindowThreadProcessId(frame,out var owner)==0 || owner!=pid || !GetWindowRect(frame,out var normal))
            throw new InvalidOperationException("Lost test frame");
        ShowWindowAsync(frame,3);
        System.Threading.Thread.Sleep(800);
        if (!IsZoomed(frame)) throw new InvalidOperationException("Maximize failed");
        foreach (var full in new[]{true,false}) {
            if (GetWindowThreadProcessId(frame,out owner)==0 || owner!=pid ||
                !PostMessageW(frame,0x8000+52,IntPtr.Zero,IntPtr.Zero)) throw new InvalidOperationException("Lost frame");
            System.Threading.Thread.Sleep(800);
            CheckWindowMode(frame, full);
            if ((GetWindowLongW(frame,-16)<0)!=full || (!full && !IsZoomed(frame)))
                throw new InvalidOperationException("Fullscreen did not retain maximized state");
        }
        ShowWindowAsync(frame,9);
        System.Threading.Thread.Sleep(800);
        if (!GetWindowRect(frame,out var result) || !normal.Equals(result))
            throw new InvalidOperationException("Fullscreen changed normal bounds");
    }
    public static bool Send(IntPtr h, uint pid, bool quit) => Send(h, pid, quit, h);
    static bool Send(IntPtr h, uint pid, bool quit, IntPtr frame) {
        if (h == IntPtr.Zero || GetWindowThreadProcessId(h, out uint actual) == 0 || actual != pid) return false;
        if (GetForegroundWindow() != frame) {
            Console.WriteLine("Waiting for keyboard focus on test viewer " + h);
            for (int n = 0; n < 900 && GetForegroundWindow() != frame; ++n) System.Threading.Thread.Sleep(50);
            if (GetForegroundWindow() != frame) throw new InvalidOperationException("Test viewer has no keyboard focus");
        }
        if (GetWindowThreadProcessId(h, out actual) == 0 || actual != pid) return false;
        int[] vk = {0x11, 0x10, 0x12, quit ? 0x51 : 0x44};
        int[] scan = {0x1d, 0x2a, 0x38, quit ? 0x10 : 0x20};
        for (int i=0; i<4; i++)
            if (!PostMessageW(h, 0x100, (IntPtr)vk[i], (IntPtr)((scan[i]<<16)|1))) return false;
        for (int i=3; i>=0; i--)
            if (!PostMessageW(h, 0x101, (IntPtr)vk[i], (IntPtr)unchecked((int)(0xc0000001u|((uint)scan[i]<<16))))) return false;
        return true;
    }
}
'@
}
function Test-LockNotification($sessionId, $windows) {
    if (!$windows.Count -or !(Invoke-LocalRequest $server @{op='sessionLocked'}).ok) { throw 'Lock notification rejected' }
    Start-Sleep -Seconds 3
    $after = (Invoke-LocalRequest $client @{op='showViewer';session=$sessionId}).windows
    if (($after -join ',') -ne ($windows -join ',') -or (Invoke-LocalRequest $server @{op='status'}).viewers -ne 1) {
        throw 'Lock notification lost the stream'
    }
    Write-Output "PASS same $($windows.Count) viewer processes after lock notification and renewal"
}
# The host stays ready between sessions and also logs its own tests. Only the last stream counts.
function Get-SessionOutputs($file) {
    $log = @(Get-Content -LiteralPath $file)
    $begin = ($log | Select-String 'New streaming session started' | Select-Object -Last 1).LineNumber
    $log | Select-Object -Skip $begin | ForEach-Object { if ($_ -match 'Desktop output: (.+)$') { $Matches[1] } }
}
function Get-AdjacentScreens {
    # A focus click can strand the pointer on a display touching only at a corner.
    $primary = [Windows.Forms.Screen]::PrimaryScreen
    [Windows.Forms.Screen]::AllScreens | Where-Object {
        $edge = [Drawing.Rectangle]::Intersect($primary.Bounds, $_.Bounds)
        !$_.Primary -and ($edge.Width -gt 0 -or $edge.Height -gt 0)
    }
}
function Test-EmergencyStop {
    Initialize-ShortcutTest
    Set-TestRule $server $second.id 'instant'
    Set-TestRule $client $first.id 'ask'
    if (!(Invoke-LocalRequest $client @{op='pause';enabled=$false}).ok) { throw 'Cannot resume host' }
    $screens = @(Get-AdjacentScreens)
    if (!$screens.Count) { $screens = @([Windows.Forms.Screen]::PrimaryScreen) }
    $open = $open.Clone()
    $open.display = '\\.\DISPLAY99999'
    if (!(Invoke-LocalRequest $client $open).ok) {
        $state = Invoke-LocalRequest $client @{op='status'}
        throw "Missing display request rejected before launch (online=$($state.computers[0].online), error=$($state.error))"
    }
    $result = Wait-StreamResult $client
    if ($result.playing -or $result.error -ne 'client-5') {
        throw "Wrong result for missing display (playing=$($result.playing), error=$($result.error))"
    }
    $null = Wait-AccessState $server {param($s) !$s.viewers}
    Write-Output 'PASS missing local display refused and host lease cleared'
    foreach ($emergency in $false,$true) {
        $device = $screens[([int]$emergency % $screens.Count)].DeviceName
        $open.display = [ShortcutTest]::Monitor($device)
        $routing = if ($open.display -eq $device) { 'device name' } else { 'monitor ID' }
        $open.shortcuts = $emergency
        $open.fullscreen = !$emergency
        if (!(Invoke-LocalRequest $server @{op='connect';id=$second.id}).ok) { throw 'Cannot request reverse session' }
        $null = Wait-AccessState $client {param($s) $s.incoming.Count -eq 1}
        $target = [IO.Path]::GetFullPath("$b-app/client/ChubbyLight.exe")
        # Catch a visible windowed frame before playback is acknowledged.
        $checkOpening = {
            foreach ($process in Get-Process -Name ChubbyLight -ErrorAction SilentlyContinue) {
                if ($process.Path -eq $target -and $process.MainWindowHandle -ne [IntPtr]::Zero) {
                    [ShortcutTest]::CheckWindowMode($process.MainWindowHandle,$open.fullscreen)
                }
            }
        }
        if (!(Invoke-LocalRequest $client $open).ok -or !(Wait-StreamResult $client $checkOpening).playing) { throw 'No viewer for shortcut test' }
        $viewer = @(Get-Process -Name ChubbyLight | Where-Object { $_.Path -eq $target -and $_.MainWindowHandle -ne [IntPtr]::Zero })
        if ($viewer.Count -ne 1) { throw 'Expected one isolated viewer window' }
        if ($viewer[0].MainWindowTitle -ne "$($first.name) - ChubbyLight") { throw 'Missing remote PC name in viewer' }
        $window = $viewer[0].MainWindowHandle
        if ([Windows.Forms.Screen]::FromHandle($window).DeviceName -ne $device) { throw 'Viewer on wrong local display' }
        [ShortcutTest]::CheckWindowMode($window,$open.fullscreen)
        Write-Output "PASS local destination $device by $routing, fullscreen=$($open.fullscreen)"
        # Verify that the same viewer handles keyboard input after focus returns.
        if (![ShortcutTest]::Send($window,$viewer[0].Id,$false)) { throw 'Cannot target test viewer' }
        $null = Wait-AccessState $client {param($s) $s.playing -and [ShortcutTest]::IsIconic($window)}
        if (![ShortcutTest]::ShowWindowAsync($window,9)) { throw 'Cannot restore test viewer' }
        # IsIconic clears before Windows finishes moving the window back to its monitor.
        $null = Wait-AccessState $client {param($s)
            $s.playing -and ![ShortcutTest]::IsIconic($window) -and
                [Windows.Forms.Screen]::FromHandle($window).DeviceName -eq $device
        } 3
        if ([Windows.Forms.Screen]::FromHandle($window).DeviceName -ne $device) { throw 'Restored on wrong monitor' }
        [ShortcutTest]::CheckWindowMode($window,$open.fullscreen)
        if ($emergency) {
            if (![ShortcutTest]::Send($window,$viewer[0].Id,$true)) { throw 'Cannot target restored viewer' }
        } else {
            if (!$viewer[0].CloseMainWindow()) { throw 'Cannot close test viewer' }
            Write-Output 'PASS named window, hide shortcut and resume without disconnecting'
        }
        $script:held = $false
        $state = Wait-AccessState $client {param($s) if ($s.streams.closing -contains $true) { $script:held = $true }; !$s.watching}
        if (!$script:held) { throw 'Viewer closed without announcing it' }
        if (!$emergency) {
            if ($state.incoming.Count -ne 1) { throw 'Window close stopped a separate request' }
            if (!(Invoke-LocalRequest $client @{op='disconnectAll'}).ok) { throw 'Emergency stop unavailable' }
        } elseif ($state.incoming.Count) { throw 'Emergency shortcut did not stop both directions' }
        $null = Wait-AccessState $server {param($s) !$s.watching -and !$s.viewers}
    }
    Write-Output 'PASS viewer close preserves reverse request, emergency shortcut ends both directions'
    if (!(Invoke-LocalRequest $server @{op='connect';id=$second.id}).ok) { throw 'Cannot request reverse session' }
    $null = Wait-AccessState $client {param($s) $s.incoming.Count -eq 1}
    if (!(Invoke-LocalRequest $client $open).ok -or !(Wait-StreamResult $client).playing) { throw 'No viewer for stop sharing' }
    if (!(Invoke-LocalRequest $client @{op='stopSharing'}).ok) { throw 'Cannot decline reverse request' }
    $null = Wait-AccessState $server {param($s) !$s.watching -and $s.viewers -eq 1}
    $state = Invoke-LocalRequest $client @{op='status'}
    if (!$state.playing -or $state.incoming.Count) { throw 'Stop sharing changed the wrong direction' }
    if (!(Invoke-LocalRequest $server @{op='stopSharing'}).ok) { throw 'Cannot stop sharing' }
    $null = Wait-AccessState $client {param($s) !$s.watching}
    $state = Invoke-LocalRequest $server @{op='status'}
    if ($state.viewers -or $state.paused -or $state.pauseMinutes) { throw 'Stop sharing changed host policy' }
    Write-Output 'PASS stop sharing ends only inbound streams and requests without pausing'
    $connection = Invoke-LocalRequest $client $open
    if (!$connection.ok -or !(Wait-StreamResult $client).playing) { throw 'No viewer for session change' }
    $windows = (Invoke-LocalRequest $client @{op='showViewer';session=$connection.session}).windows
    Test-LockNotification $connection.session $windows
    if (!(Invoke-LocalRequest $server @{op='sessionInactive'}).ok) { throw 'Cannot notify Windows session change' }
    $state = Wait-AccessState $client {param($s) !$s.watching}
    if ($state.error -ne 'desktop-inactive' -or !$state.computers[0].online -or (Invoke-LocalRequest $server @{op='status'}).viewers) {
        throw "Wrong result after session change (error=$($state.error))"
    }
    Write-Output 'PASS Windows session disconnect ends capture and reports why to the viewer'
    if (!(Invoke-LocalRequest $client $open).ok -or !(Wait-StreamResult $client).playing) { throw 'No viewer for timed stop' }
    if (!(Invoke-LocalRequest $server @{op='pauseHosting';hours=1}).ok) { throw 'Cannot pause active host' }
    $null = Wait-AccessState $client {param($s) !$s.watching}
    $state = Invoke-LocalRequest $server @{op='status'}
    if ($state.viewers -or $state.paused -or $state.pauseMinutes -ne 60) { throw 'Wrong pause state' }
    if (!(Invoke-LocalRequest $client $open).ok -or (Wait-StreamResult $client).error -ne 'denied') { throw 'Hosting pause ignored' }
    Write-Output 'PASS timed stop ends playback and refuses next stream'
}
function Test-ScreenGroup {
    Initialize-ShortcutTest
    Add-Type -AssemblyName System.Windows.Forms
    $outputs = @([Windows.Forms.Screen]::PrimaryScreen) + @(Get-AdjacentScreens)
    if ($outputs.Count -lt 2) { throw 'Two displays sharing an edge required' }
    $routes = foreach ($i in 0..1) {
        $sourceId = [ShortcutTest]::Monitor($outputs[$i].DeviceName,$true).ToUpperInvariant()
        if ($sourceId -cnotin $second.computers[0].screens.id) { throw 'Expected both capture devices' }
        @{screen=$sourceId;display=[ShortcutTest]::Monitor($outputs[1-$i].DeviceName)
          width=1280;height=720;fps=30;bitrate=5000;playback=@{codec=1}}
    }
    $open = @{op='connect';id=$first.id;fullscreen=(!$Combined);routes=$routes;shown=@{feature='Multiple screens';combined=[bool]$Combined}}
    # The viewing PC would keep a host ready on the ports of the first one.
    if (!(Invoke-LocalRequest $client @{op='pause';enabled=$true}).ok) { throw 'Cannot stop sharing' }
    Start-Sleep -Seconds 1
    if (!($Selection -band 8)) {
        if ((Invoke-LocalRequest $client $open).ok) { throw 'Missing screen feature accepted' }
        Write-Output 'PASS several screens are refused before launch if they were not ticked'
        return
    }
    $bad = $open.Clone()
    foreach ($field in 'screen','bitrate') {
        $bad.routes = $routes[0],$routes[1].Clone()
        $bad.routes[1][$field] = if ($field -eq 'bitrate') { 0 } else { $routes[0][$field] }
        if ((Invoke-LocalRequest $client $bad).ok) { throw "Invalid second $field accepted" }
    }
    $bad.routes = $routes
    foreach ($shown in $null,@{feature='Unknown';combined=$false},@{feature='Multiple screens';pictures=@()}) {
        if ($shown) { $bad.shown = $shown } else { $bad.Remove('shown') }
        if ((Invoke-LocalRequest $client $bad).ok) { throw 'Two screens accepted without the feature that shows them' }
    }
    if ($Combined) { $routes[1].display = $routes[0].display }
    Set-TestRule $server $second.id 'pin'
    $session = Invoke-LocalRequest $client $open
    if (!$session.ok) { throw 'Cannot request two screens' }
    $state = Wait-AccessState $client {param($s) $s.challenge -eq 'pin'}
    $pending = Invoke-LocalRequest $server @{op='status'}
    if ($pending.viewers -or $pending.incoming.Count -ne 1) { throw 'Expected one group challenge' }
    Send-TestCredential $client $state $pending.incoming[0].pin
    $result = Wait-StreamResult $client
    if (!$result.playing -or $result.streams.Count -ne 1) { throw "Missing group frames ($($result.error))" }
    Start-Sleep -Seconds 4
    $windows = (Invoke-LocalRequest $client @{op='showViewer';session=$session.session}).windows
    if ($windows.Count -ne 2 -or $windows[0] -eq $windows[1] -or
        (Invoke-LocalRequest $server @{op='status'}).viewers -ne 1) { throw 'Expected one lease for two viewers' }
    Test-LockNotification $session.session $windows
    foreach ($i in 0..1) {
        $view = Get-Process -Id $windows[$i]
        if ($view.Path -ne [IO.Path]::GetFullPath("$b-app/client/ChubbyLight.exe")) { throw 'Wrong viewer process' }
        $target = if ($Combined) { $outputs[1] } else { $outputs[1-$i] }
        if ($Combined -and $i) {
            if ($view.MainWindowHandle -ne [IntPtr]::Zero) { throw 'Second viewer escaped the frame' }
        } elseif (!$view.MainWindowHandle -or [Windows.Forms.Screen]::FromHandle($view.MainWindowHandle).DeviceName -ne $target.DeviceName) {
            throw "Wrong local output for window $i"
        } else {
            [ShortcutTest]::CheckWindowMode($view.MainWindowHandle,$open.fullscreen)
        }
        $captures = @(Get-SessionOutputs "$a-app/features/Host/config/$i/sunshine.log")
        if (!$captures.Count -or ($captures -ne $outputs[$i].DeviceName)) { throw "Wrong capture for window $i" }
        Write-Output "PASS $($captures[0]) to $($target.DeviceName)"
    }
    if ($Combined) {
        $view = Get-Process -Id $windows[0]
        $frame = $view.MainWindowHandle
        foreach ($mode in 3,9) {
            if (![ShortcutTest]::Tiled($frame,$windows[0],$windows[1])) { throw 'Missing or overlapping screen tiles' }
            $null = [ShortcutTest]::ShowWindowAsync($frame,$mode)
            Start-Sleep -Milliseconds 1200
        }
        if (![ShortcutTest]::Tiled($frame,$windows[0],$windows[1])) { throw 'Tiles did not survive restore' }
        [ShortcutTest]::CheckFullscreen($frame,$windows[0])
        if (![ShortcutTest]::Tiled($frame,$windows[0],$windows[1])) { throw 'Tiles did not survive fullscreen' }
        Write-Output 'PASS two visible tiles after maximize, fullscreen and restore'
        if ($Shortcut) {
            if (![ShortcutTest]::HideFromSecondTile($frame,$windows[1])) { throw 'Second tile did not receive focus' }
            for ($i=0; $i -lt 50 -and ![ShortcutTest]::IsIconic($frame); $i++) { Start-Sleep -Milliseconds 100 }
            if (![ShortcutTest]::IsIconic($frame)) { throw 'Shortcut did not minimize the frame' }
            $null = [ShortcutTest]::ShowWindowAsync($frame,9)
            Start-Sleep -Milliseconds 800
            if (![ShortcutTest]::Tiled($frame,$windows[0],$windows[1])) { throw 'Tiles did not return' }
            Write-Output 'PASS right tile received focus and minimized both screens'
        }
    }
    if (!$view.CloseMainWindow()) { throw 'Cannot close the test window' }
    $null = Wait-AccessState $client {param($s) !$s.streams.Count}
    $null = Wait-AccessState $server {param($s) !$s.viewers}
    if (Get-Process -Id $windows -ErrorAction SilentlyContinue) { throw 'A viewer survived group close' }
    Write-Output 'PASS one PIN, both frames, destination checks, renewal and group close'
}
function Test-MultipleStreams {
    # Fan out only discovery packets inside loopback. TLS, admission and both media paths are real.
    $c = Join-Path $folder.FullName 'three'
    & $package --install $Selection "$c-app" | Out-Host
    if ($LASTEXITCODE) { throw 'Third install failed' }
    $ports = Get-TestDiscoveryPort 4
    $relay = Start-ThreadJob -ArgumentList $ports -ScriptBlock {
        param($one,$two,$three,$hub)
        $ErrorActionPreference = 'Stop'
        $clients = @{}
        $sockets = @()
        try {
            foreach ($ip in '127.0.0.1','127.0.0.2') {
                $sockets += [Net.Sockets.UdpClient]::new([Net.IPEndPoint]::new([Net.IPAddress]::Parse($ip),$hub))
            }
            while ($true) {
                foreach ($socket in $sockets) {
                    if (!$socket.Available) { continue }
                    $from = [Net.IPEndPoint]::new([Net.IPAddress]::Any,0)
                    try { $bytes = $socket.Receive([ref]$from) }
                    catch [Net.Sockets.SocketException] {
                        if ($_.Exception.SocketErrorCode -eq 'ConnectionReset') { continue }
                        throw
                    }
                    if (![Net.IPAddress]::IsLoopback($from.Address)) { continue }
                    if ($bytes.Length -eq 29) {
                        $clients[[Convert]::ToHexString($bytes,13,16)] = $from
                        foreach ($port in $one,$two) { $null = $sockets[0].Send($bytes,29,'127.0.0.1',$port) }
                        $null = $sockets[1].Send($bytes,29,'127.0.0.2',$three)
                    } elseif ($bytes.Length -eq 82) {
                        $target = $clients[[Convert]::ToHexString($bytes,0,16)]
                        if ($target) { $null = $socket.Send($bytes,82,$target) }
                    }
                }
                Start-Sleep -Milliseconds 8
            }
        } finally { foreach ($socket in $sockets) { $socket.Dispose() } }
    }
    try {
        $profiles = $a,$b,$c
        $nodes = foreach ($i in 0..2) {
            $dir = $profiles[$i]
            $binary = "$dir-app/ChubbyService.exe"
            & $binary activate $dir "$dir-app/household.bin" | Out-Null
            if ($LASTEXITCODE) { throw 'Activation failed' }
            $ip = if ($i -eq 2) { '127.0.0.2' } else { '127.0.0.1' }
            Start-TestService $binary $dir $ports[$i] $ports[3] -Address $ip
        }
        $client,$left,$right = $nodes
        # The viewing PC would keep a host ready on the ports of the first one.
        if (!(Invoke-LocalRequest $client @{op='pause';enabled=$true}).ok) { throw 'Cannot stop sharing' }
        Start-Sleep -Seconds 1
        $states = foreach ($proc in $nodes) {
            Wait-AccessState $proc {param($s) $s.active -and @($s.computers | Where-Object online).Count -eq 2} 35
        }
        foreach ($proc in $nodes) { Set-TestRule $proc '' 'instant' }
        Write-Output 'PASS three different device profiles discovered both peers'
        $open = @{op='connect';id=$states[1].id;fullscreen=$false;width=1280;height=720;fps=30;bitrate=5000}
        $other = $open.Clone()
        $other.id = $states[2].id
        Initialize-ShortcutTest
        Add-Type -AssemblyName System.Windows.Forms
        $sources = @($states[0].computers | Where-Object id -eq $open.id | ForEach-Object screens)
        $secondary = @([Windows.Forms.Screen]::AllScreens | Where-Object { !$_.Primary })
        if ($secondary.Count) {
            $expected = $secondary[0].DeviceName
            $hostId = [ShortcutTest]::Monitor($expected,$true).ToUpperInvariant()
            if ($hostId -cnotin $sources.id) { throw "Missing secondary output $expected in host list" }
            $open.screen = $hostId
        }
        $missing = $open.Clone()
        $missing.screen = '0' * 64
        if (!(Invoke-LocalRequest $client $missing).ok -or (Wait-StreamResult $client).error -ne 'screen-missing' -or
            (Invoke-LocalRequest $left @{op='status'}).viewers) { throw 'Missing host screen was not refused' }
        $first = Invoke-LocalRequest $client $open
        if (!$first.session -or !(Wait-StreamResult $client).playing) { throw 'No first frame on left' }
        if ($secondary.Count) {
            $targets = @(Get-SessionOutputs "$b-app/features/Host/config/0/sunshine.log")
            if (!$targets.Count -or ($targets -ne $expected)) { throw "Wrong host capture for $expected" }
            Write-Output "PASS secondary host capture $expected by persistent ID, missing screen refused"
        }
        if ((Invoke-LocalRequest $client $open).ok) { throw 'Duplicate destination accepted' }
        Set-TestRule $right $states[0].id 'pin'
        $pending = Invoke-LocalRequest $client $other
        $state = Wait-AccessState $client {param($s) $s.challenge -eq 'pin' -and $s.streams.Count -eq 2}
        if (!$state.streams[0].playing -or $state.streams[1].playing) { throw 'First connection interrupted by PIN' }
        if (!(Invoke-LocalRequest $client @{op='disconnect';session=$pending.session}).ok) { throw 'Cancel failed' }
        $null = Wait-AccessState $right {param($s) !$s.incoming.Count}
        Set-TestRule $right $states[0].id 'instant'
        $next = Invoke-LocalRequest $client $other
        $result = Wait-StreamResult $client
        if (!$next.session -or !$result.playing -or $result.streams.Count -ne 2) { throw "No second frame ($($result.error))" }
        if ((Invoke-LocalRequest $client @{op='disconnect';session=$pending.session}).ok -or
            (Invoke-LocalRequest $client @{op='showViewer';session=$pending.session}).ok) { throw 'Stale session accepted' }
        Start-Sleep -Seconds 4
        $workers = foreach ($entry in $first,$next) {
            $pidValue = (Invoke-LocalRequest $client @{op='showViewer';session=$entry.session}).showViewer
            if (!$pidValue) { throw 'Viewer lost' }
            Get-Process -Id $pidValue
        }
        if ($workers[0].Id -eq $workers[1].Id -or @($workers | Where-Object { $_.Path -ne [IO.Path]::GetFullPath("$a-app/client/ChubbyLight.exe") -or $_.MainWindowHandle -eq [IntPtr]::Zero }).Count) {
            throw 'Expected two distinct viewer windows from the installed client'
        }
        foreach ($hostProcess in $left,$right) {
            if ((Invoke-LocalRequest $hostProcess @{op='status'}).viewers -ne 1) { throw 'Host lease was lost' }
        }
        Write-Output 'PASS two live windows, lease renewal, duplicate rejection and stale disconnect after PIN cancellation'
        if (!(Invoke-LocalRequest $client @{op='disconnect';session=$first.session}).ok) { throw 'Disconnect failed' }
        $last = Wait-AccessState $client {param($s) $s.streams.Count -eq 1}
        if (!$last.playing -or $last.streams[0].session -ne $next.session) { throw 'Wrong viewer stopped' }
        $null = Wait-AccessState $left {param($s) !$s.viewers}
        $reopened = Invoke-LocalRequest $client $open
        if (!$reopened.ok -or !(Wait-StreamResult $client).playing) { throw 'Left reconnect failed' }
        if ((Invoke-LocalRequest $client @{op='disconnect';session=$first.session}).ok) { throw 'Reused an old stream ID' }
        # Crash the previously checked background test worker, never a process found by name.
        $workers[1].Kill()
        $remaining = Wait-AccessState $client {param($s) $s.streams.Count -eq 1}
        if (!$remaining.playing -or $remaining.streams[0].session -ne $reopened.session) { throw 'Background crash ended both streams' }
        $null = Wait-AccessState $right {param($s) !$s.viewers}
        Write-Output 'PASS individual disconnect, stale action after reconnect and isolated viewer crash'
        $last = Invoke-LocalRequest $client $other
        if (!$last.ok -or !(Wait-StreamResult $client).playing) { throw 'Right reconnect failed' }
        $worker = Get-Process -Id (Invoke-LocalRequest $client @{op='showViewer';session=$last.session}).showViewer
        if ($worker.Path -ne [IO.Path]::GetFullPath("$a-app/client/ChubbyLight.exe") -or
            ![ShortcutTest]::Send($worker.MainWindowHandle,$worker.Id,$true)) { throw 'Cannot target test viewer' }
        foreach ($proc in $nodes) {
            $null = Wait-AccessState $proc {param($s) !$s.streams.Count -and !$s.viewers}
            Stop-TestService $proc
        }
        Write-Output 'PASS emergency shortcut in one viewer ends both streams and releases both hosts'
    } finally {
        Stop-Job $relay
        Receive-Job $relay
        Remove-Job $relay
    }
}
function Test-ProtectedHousehold {
    $root = $folder.FullName
    $manager = [guid]::NewGuid().ToString()
    $options = @{management='protected';managementPassword=$manager;join='pin';joinPassword=''}
    $file = "$root/invitation.bin"
    ($options | ConvertTo-Json -Compress) | & $Creator prepare-configured "$root/first" $file
    if ($LASTEXITCODE) { throw 'Configured preparation failed' }
    $draft = & $Creator draft "$root/first" | ConvertFrom-Json
    if (!$draft.password) { throw 'Missing protected draft' }
    & $Creator prepare "$root/first" "$root/unauthorized.bin" 2>$null
    if (!$LASTEXITCODE -or (Test-Path "$root/unauthorized.bin")) { throw 'Unprotected repeat export' }
    @{password=$manager} | ConvertTo-Json -Compress | & $Creator recover "$root/first" "$root/recovered.bin"
    if ($LASTEXITCODE -or (Get-FileHash $file).Hash -cne (Get-FileHash "$root/recovered.bin").Hash) {
        throw 'Draft did not reproduce the same invitation'
    }
    $bin = $exe
    if ($Preparer) {
        & $Preparer --prepare $Selection "$root/first.exe" $file | Out-Host
        if ($LASTEXITCODE) { throw 'Protected file creation failed' }
        & "$root/first.exe" --install $Selection "$root/app" | Out-Host
        if ($LASTEXITCODE) { throw 'Protected extraction failed' }
        $bin = "$root/app/ChubbyService.exe"
        $file = "$root/app/household.bin"
    }
    foreach ($device in 'first','second') {
        # PowerShell only waits for a windowless program when its output goes somewhere.
        & $bin activate "$root/$device" $file | Out-Host
        if ($LASTEXITCODE) { throw "Failed to activate $device" }
    }
    $firstPort, $secondPort = Get-TestDiscoveryPort 2
    $server = Start-TestService $bin "$root/first" $firstPort $secondPort
    $client = Start-TestService $bin "$root/second" $secondPort $firstPort
    $pending = Wait-AccessState $client {param($s) $s.challenge -eq 'pin'}
    $hostState = Invoke-LocalRequest $server @{op='status'}
    $notice = $hostState.incoming[0]
    if (!$notice.joining -or $pending.active -or $notice.id -cne $pending.id -or
        !$pending.joining -or $notice.rule -ne 'ask' -or $notice.pin) { throw 'The PIN is there before the password of the Hive' }
    if ((Invoke-LocalRequest $server @{op='answer';id=$notice.id;certificate=$notice.certificate;allow=$true}).ok) {
        throw 'Stream prompt approved enrollment'
    }
    $show = @{op='answer';joining=$true;id=$notice.id;certificate=$notice.certificate;allow=$true;password='wrong'}
    if ((Invoke-LocalRequest $server $show).reason -cne 'password' -or (Invoke-LocalRequest $server @{op='status'}).incoming[0].pin) { throw 'A wrong password shows the PIN' }
    $show.password = $manager
    if (!(Invoke-LocalRequest $server $show).ok) { throw 'The password does not show the PIN' }
    $notice = (Invoke-LocalRequest $server @{op='status'}).incoming[0]
    if ($notice.rule -ne 'pin' -or $notice.pin -notmatch '^[0-9]{8}$' -or (Invoke-LocalRequest $client @{op='status'}).active) { throw 'Bad PIN challenge' }
    Send-TestCredential $client $pending 'incorrect'
    $null = Wait-AccessState $client {param($s) $s.credentialRejected}
    Send-TestCredential $client $pending $notice.pin
    $guest = Wait-TestPeer $client
    $owner = Wait-TestPeer $server
    if (!$guest.hive.password -or $guest.hive.mode -ne 'protected' -or $guest.defaultRule -ne 'ask' -or
        $guest.id -cne $pending.id -or $owner.incoming.Count) { throw 'Policy mismatch' }
    Write-Output 'PASS protected setup, one-time enrollment PIN, a new PC that asks first and management policy'

    if ((Invoke-Management $client @{op='replace';password='wrong'}).ok) {
        throw 'Wrong management password accepted'
    }
    $copy = Invoke-Management $client @{op='copy';password=$manager}
    if (!$copy.ok -or ($copy.invitation | ConvertFrom-Json).body.features) { throw 'Member could not make a copy' }
    $config = @{op='configure';management='restricted';admins=@($guest.id);managementPassword='';
                join='ask';joinPassword=$null;password=$manager}
    if (!(Invoke-Management $client $config).ok) { throw 'Restriction failed' }
    $null = Wait-AccessState $server {param($s) $s.hive.mode -eq 'restricted' -and !$s.hive.canManage}
    if ((Invoke-Management $server @{op='copy';password=''}).ok) {
        throw 'Non-administrator allowed'
    }
    $stale = @{op='remove';id=$owner.id;revision=$owner.hive.revision;password=''}
    if ((Invoke-LocalRequest $client @{op='manage';command=$stale}).ok) { throw 'Stale edit accepted' }
    $new = Invoke-Management $client @{op='replace';password=''}
    if ((Invoke-LocalRequest $client @{op='status'}).hive.revision -cne $new.revision) {
        throw 'Old invitation revoked before successful export'
    }
    if (!$new.ok -or ($new.invitation | ConvertFrom-Json).body.token -ceq ($copy.invitation | ConvertFrom-Json).body.token) {
        throw 'Invitation was not replaced'
    }
    [IO.File]::WriteAllText("$root/next.bin", $new.invitation)
    Stop-TestService $server
    if ($Preparer) {
        & "$root/app/Runner.exe" --repack $Selection "$root/next.exe" "$root/next.bin" | Out-Host
        if ($LASTEXITCODE) { throw 'Installed PC could not recreate package' }
        & $Preparer --verify $Selection "$root/next.exe" | Out-Host
        if ($LASTEXITCODE) { throw 'Recreated package rejected by publisher' }
        & "$root/next.exe" --install $Selection "$root/third-app" | Out-Host
        if ($LASTEXITCODE) { throw 'Regenerated installer failed' }
        $bin = "$root/third-app/ChubbyService.exe"
        $file = "$root/third-app/household.bin"
    } else { $file = "$root/next.bin" }
    $publish = @{op='published';ticket=$new.ticket;revision=$new.revision}
    if (!(Invoke-LocalRequest $client @{op='manage';command=$publish}).ok -or
        (Invoke-LocalRequest $client @{op='manage';command=$publish}).ok) { throw 'Invitation publish failed or replayed' }
    $third = Start-TestService $bin "$root/third" $firstPort $secondPort $file
    $prior = Wait-AccessState $third {param($s) $s.challenge -eq 'ask'}
    if ((Invoke-LocalRequest $third @{op='connect';id=$guest.id}).ok) { throw 'Setup allowed streaming' }
    Stop-TestService $third
    $third = Start-TestService $bin "$root/third" $firstPort $secondPort $file
    $applicant = Wait-AccessState $third {param($s) $s.challenge -eq 'ask'}
    if ($prior.id -cne $applicant.id -or $prior.attempt -ceq $applicant.attempt) { throw 'Stale enrollment attempt' }
    $approval = (Invoke-LocalRequest $client @{op='status'}).incoming[0]
    if (!$approval.joining -or $approval.id -cne $applicant.id) { throw 'Missing enrollment approval' }
    $answer = @{op='answer';joining=$true;id=$approval.id;certificate=$approval.certificate;allow=$true}
    if (!(Invoke-LocalRequest $client $answer).ok) { throw 'Enrollment approval failed' }
    $admitted = Wait-AccessState $third {param($s) $s.active -and $s.computers.Count -eq 2}
    if ($admitted.hive.canManage -or $admitted.defaultRule -ne 'ask') { throw 'Incorrect new member rules' }
    Stop-TestService $third
    $third = Start-TestService $bin "$root/third" $firstPort $secondPort
    if (!(Invoke-LocalRequest $third @{op='pause';enabled=$true}).ok -or
        !(Invoke-LocalRequest $third @{op='setRule';id=$guest.id;rule='block';password=''}).ok) { throw 'Cannot set local restrictions' }
    Stop-TestService $third
    $remove = @{op='remove';id=$admitted.id;password=''}
    if (!(Invoke-Management $client $remove).ok) { throw 'Cannot revoke' }
    if ((Invoke-LocalRequest $client @{op='status'}).computers.Count -ne 1) { throw 'Revoked peer still present' }
    $config.password = ''
    $config.join = 'password'
    $config.joinPassword = [guid]::NewGuid().ToString()
    if (!(Invoke-Management $client $config).ok) { throw 'Password enrollment policy failed' }
    $rejoin = Invoke-Management $client @{op='copy';password=''}
    if (!$rejoin.ok) { throw 'Cannot issue new file' }
    $updated = "$root/rejoin.bin"
    [IO.File]::WriteAllText($updated,$rejoin.invitation)
    if ((& $bin inspect "$root/third" $updated | Write-Output) -cne 'rejoin') { throw 'Rejoin unavailable' }
    $profile = "$root/third/profile.bin"
    $saved = (Get-FileHash $profile).Hash
    $third = Start-TestService $bin "$root/third" $firstPort $secondPort $updated -Rejoin
    $credentials = Wait-AccessState $third {param($s) $s.challenge -eq 'password'}
    Send-TestCredential $third $credentials 'wrong'
    $null = Wait-AccessState $third {param($s) $s.credentialRejected}
    Stop-TestService $third
    if ((Get-FileHash $profile).Hash -cne $saved) { throw 'Rejected rejoin changed profile' }
    $third = Start-TestService $bin "$root/third" $firstPort $secondPort $updated -Rejoin
    $credentials = Wait-AccessState $third {param($s) $s.challenge -eq 'password'}
    $stale = Invoke-LocalRequest $third @{op='credential';challenge='password';attempt='expired';value='ignored'}
    if ($stale.ok -or !$stale.stale -or (Invoke-LocalRequest $third @{op='status'}).attempt -cne $credentials.attempt) {
        throw 'An old credential disrupted the new attempt'
    }
    Send-TestCredential $third $credentials $config.joinPassword
    $ready = Wait-AccessState $third {param($s) $s.admitted}
    if ($ready.active -or (Get-FileHash $profile).Hash -cne $saved) { throw 'Committed rejoin before setup confirmed' }
    if (!(Invoke-LocalRequest $third @{op='confirmRejoin'}).active) { throw 'Failed to confirm rejoin' }
    if ((Invoke-LocalRequest $third @{op='confirmRejoin'}).ok) { throw 'Confirmed rejoin twice' }
    $rejoined = Wait-AccessState $third {param($s) $s.active}
    $former = @($rejoined.computers | Where-Object id -eq $guest.id)
    if (!$rejoined.paused -or $rejoined.id -ceq $admitted.id -or $former.Count -ne 1 -or $former[0].rule -ne 'block') {
        throw 'Rejoin lost restrictions or reused a removed device key'
    }
    Stop-TestService $third
    Stop-TestService $client
    Write-Output 'PASS cancelled and accepted password rejoin, new device key and preserved local blocks'
    Write-Output 'PASS management from second PC, restricted access, replacement, non-founder enrollment, approval and removal'
}
try {
    $liveTest = & "$PSScriptRoot/Reserve-StreamPorts.ps1"
    $configured = [Text.Encoding]::Latin1.GetString([Text.Encoding]::Unicode.GetBytes('prepare-configured'))
    if ($Preparer) {
        $tools = Join-Path $folder.FullName 'setup'
        & $Preparer --extract-setup $tools | Out-Host
        if ($LASTEXITCODE -or (Test-Path "$tools/client/ChubbyLight.exe") -or (Test-Path "$tools/ChubbyService.exe")) {
            throw 'Expected only the public setup and its dependencies'
        }
        & "$tools/client/PrepareUI.exe" --check-setup | Out-Host
        if ($LASTEXITCODE) { throw 'Cannot load the packaged wizard' }
        $Creator = "$tools/PrepareHive.exe"
        $wizard = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes("$tools/client/PrepareUI.exe"))
        $helper = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($Creator))
        if (!$wizard.Contains('accessOptions') -or !$wizard.Contains('--prepare') -or !$helper.Contains($configured)) {
            throw 'Missing public setup code'
        }
    } elseif (!$Creator) {
        $Creator = Join-Path (Split-Path $exe) '../PrepareHive.exe'
    }
    $Creator = (Resolve-Path -LiteralPath $Creator).Path
    if ($Access) { Test-ProtectedHousehold; return }
    $a = Join-Path $folder.FullName 'one'
    $b = Join-Path $folder.FullName 'two'
    $file = Join-Path $folder.FullName 'household.bin'
    if ($packaged) {
        $defaults = @{management='open';managementPassword='';join='instant';joinPassword=''}
        '{}' | & $Creator prepare-configured $a $file
        if ($LASTEXITCODE -ne 2 -or (Test-Path $file)) { throw 'Malformed setup data not distinguished' }
        $invalid = $defaults.Clone()
        $invalid.join = 'invalid'
        $invalid | ConvertTo-Json -Compress | & $Creator prepare-configured $a $file
        if ($LASTEXITCODE -ne 3 -or (Test-Path $file)) { throw 'Invalid access policy not distinguished' }
        $defaults | ConvertTo-Json -Compress | & $Creator prepare-configured $a $file
        if ($LASTEXITCODE) { throw 'Default setup failed' }
        $original = (Get-FileHash $file).Hash
        $defaults | ConvertTo-Json -Compress | & $Creator prepare-configured "$b-conflict" $file
        if ($LASTEXITCODE -ne 4 -or (Get-FileHash $file).Hash -cne $original) { throw 'Invitation conflict mishandled' }
        Write-Output 'PASS default installer settings, invalid input, rejected policy and existing file'
    } else {
        & $Creator prepare $a $file
        if ($LASTEXITCODE) { throw 'Prepare failed' }
    }
    $hostExe = $guestExe = $exe
    $hostFile = $guestFile = $file
    if ($packaged) {
        $package = Join-Path $folder.FullName 'ChubbyLight.exe'
        if ($InstalledRunner) {
            & $InstalledRunner --repack $Selection $package $file | Out-Host
        } else {
            & $Preparer --prepare $Selection $package $file | Out-Host
        }
        if ($LASTEXITCODE) { throw 'Private file creation failed' }
        $verifier = $InstalledRunner ? $InstalledRunner : $Preparer
        & $verifier --verify $Selection $package | Out-Host
        if ($LASTEXITCODE) { throw 'Private file verification failed' }
        foreach ($dir in "$a-app","$b-app") {
            & $package --install $Selection $dir | Out-Host
            if ($LASTEXITCODE) { throw 'Extraction failed' }
            if (Get-ChildItem -LiteralPath $dir -Recurse -File | Where-Object Name -in 'PrepareUI.exe','PrepareHive.exe','ChubbyLightSetup.exe','Publisher.exe') {
                throw 'Installed public setup tools'
            }
            $parts = @(if (Test-Path -LiteralPath "$dir/features") { (Get-ChildItem -LiteralPath "$dir/features").Name })
            $offered = Get-ChildItem "$PSScriptRoot/../features/*/feature.json" | Get-Content -Raw | ConvertFrom-Json
            $wanted = @(($offered | Where-Object { $Selection -band $_.bit }).name | Where-Object { $_ })
            # A feature is a file, a folder or both.
            $chosen = @($parts | Where-Object { [IO.Path]::GetExtension($_) })
            if (Compare-Object @($wanted) @($parts | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_) } | Select-Object -Unique)) { throw "Unexpected feature files: $parts" }
        }
        $hostExe = "$a-app/ChubbyService.exe"
        $guestExe = "$b-app/ChubbyService.exe"
        # Inspect the installed service, not just the feature bit in the package.
        $service = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($hostExe))
        $viewer = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes("$a-app/client/ChubbyLight.exe"))
        if ($viewer.Contains('accessOptions') -or $viewer.Contains('--prepare') -or $service.Contains($configured)) {
            throw 'Public setup code in private runtime'
        }
        $probe = Join-Path $folder.FullName 'forbidden'
        $defaults | ConvertTo-Json -Compress | & $hostExe prepare-configured $probe "$probe.bin" 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1 -or (Test-Path $probe) -or (Test-Path "$probe.bin")) { throw 'Service allowed setup' }
        & $hostExe prepare $probe "$probe.bin" 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1 -or (Test-Path $probe) -or (Test-Path "$probe.bin")) { throw 'Service created a Hive' }
        '{"password":""}' | & $hostExe recover $a "$probe.bin" 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1 -or (Test-Path "$probe.bin")) { throw 'Service recovered a setup draft' }
        & $hostExe draft $a 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1) { throw 'Service read a setup draft' }
        Write-Output 'PASS preparation commands and UI present only in public tools'
        function Assert-Contains($binary, [bool]$expected, [string[]]$markers) {
            foreach ($marker in $markers) {
                $wide = [Text.Encoding]::Latin1.GetString([Text.Encoding]::Unicode.GetBytes($marker))
                if (($binary.Contains($marker) -or $binary.Contains($wide)) -ne $expected) {
                    throw "Unexpected $marker for selection $Selection"
                }
            }
        }
        $engine = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes("$a-app/features/Viewer/Viewer.dll"))
        Assert-Contains $viewer $true 'Home.qml','Setup.qml'
        # Nothing of the viewer is in the program that loads it.
        Assert-Contains $engine $true 'gamecontrollerdb.txt','ModeSeven.ttf','d3d11_vertex.fxc'
        Assert-Contains $viewer $false 'gamecontrollerdb.txt','ModeSeven.ttf','d3d11_vertex.fxc','avcodec-63.dll','SDL2.dll'
        Assert-Contains $viewer $false 'Prepare.qml','PcView.qml','CliPair.qml','Pair a new host','ComputerModel',
            'SdlGamepadKeyNavigation','discord-rpc.dll'
        Assert-Contains $engine $false 'PcView.qml','CliPair.qml','Pair a new host','ComputerModel','SdlGamepadKeyNavigation','discord-rpc.dll'
        if (Test-Path "$a-app/client/discord-rpc.dll") { throw 'Unused Discord integration shipped' }
        # The public wizard folder has the Qt dependencies but no installed service or runner.
        if ($Preparer) {
            Copy-Item -LiteralPath "$a-app/client/ChubbyLight.exe" -Destination "$tools/client"
        } else {
            $tools = New-Item -ItemType Directory -Path "$folder/detached"
            Copy-Item -LiteralPath "$a-app/client" -Destination "$tools/client" -Recurse
        }
        & "$tools/client/ChubbyLight.exe" --version | Out-Host
        if ($LASTEXITCODE -ne 2) { throw 'Detached client did not reject the legacy CLI' }
        $runner = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes("$a-app/Runner.exe"))
        Assert-Contains $runner $false '--prepare','--extract-setup'
        # All of a feature is in its own file. The base is the same with and without it.
        # Both share the code that walks through folders.
        $marks = @{'AI agents.exe' = 'tools/call','send_files','stopAgents','moreActivity'
                   'Copy and paste.exe' = 'ChubbyLight.Clipboard','FileContents','copies-','copyFormats','Text and media'
                   'Remote.exe' = 'SudoVDA','CL-Remote-1','DisplaySession','virtual display'
                   'Multiple screens.dll' = 'ChubbyLight.Screens','combineScreens','Stream in one window','Display disconnected'
                   'Shared control.exe' = 'ChubbyLight.Mark','Show who is in control'
                   'Microphone.exe' = 'Steam Streaming Microphone','setUpMicrophone'
                   'Hive updates.exe' = 'followHive','updateOthers'
                   'Messenger.exe' = 'ChubbyLight.Messages','sendFiles','sendFromExplorer','Show video preview','Send through ChubbyLight'}
        $sources = @{service=$service; viewer=$viewer; engine=$engine; runner=$runner
                     host=[Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes("$a-app/features/Host/ChubbyHost.exe"))}
        foreach ($name in $chosen) { $sources[$name] = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes("$a-app/features/$name")) }
        foreach ($name in $sources.Keys) {
            foreach ($feature in $marks.Keys) { Assert-Contains $sources[$name] ($name -eq $feature) $marks[$feature] }
        }
        Write-Output "PASS installed programs, UI and features for selection $Selection"
        $hostFile = "$a-app/household.bin"
        $guestFile = "$b-app/household.bin"
    }
    if ($Multiple) { Test-MultipleStreams; return }
    $one, $two = Get-TestDiscoveryPort 2
    if ($packaged) {
        $client = Start-TestService $guestExe $b $two $one $guestFile
    } else {
        & $guestExe activate $b $guestFile | Out-Host
        if ($LASTEXITCODE) { throw 'Invite failed' }
        $client = Start-TestService $guestExe $b $two $one
    }
    $initial = Invoke-LocalRequest $client @{op='status'}
    if (!$initial.ok -or $initial.active -or $initial.computers.Count) { throw 'Split household' }
    & $hostExe activate $a $hostFile | Out-Host
    if ($LASTEXITCODE) { throw 'First device failed' }
    $server = Start-TestService $hostExe $a $one $two
    if ($packaged) {
        $null = Wait-AccessState $client {param($s) $s.active}
        Stop-TestService $client
        & $guestExe activate $b $guestFile | Out-Host
        if ($LASTEXITCODE) { throw 'Enrolled device activation failed' }
        $client = Start-TestService $guestExe $b $two $one
    }
    $first = Wait-TestPeer $server
    $second = Wait-TestPeer $client
    if ($first.id -eq $second.id -or $first.computers[0].id -cne $second.id -or
        $second.computers[0].id -cne $first.id -or $second.id -cne $initial.id) { throw 'Wrong membership' }
    if ($first.defaultRule -cne 'ask' -or $second.defaultRule -cne 'ask') { throw 'A new PC lets others in without asking' }
    foreach ($pc in $server,$client) { Set-TestRule $pc '' 'instant' }
    Write-Output 'PASS same file, waiting for preparer, automatic admission and mutual discovery'
    if ($Screens) {
        Test-ScreenGroup
        Stop-TestService $client
        Stop-TestService $server
        return
    }
    # Any device in the network can claim to be this PC. The right answer has to win, even if a wrong one comes first.
    Stop-TestService $client
    $liar = Get-TestDiscoveryPort
    $lies = Start-ThreadJob {
        $socket = [Net.Sockets.UdpClient]::new([Net.IPEndPoint]::new([Net.IPAddress]::Loopback, $using:liar))
        $right = [Net.Sockets.UdpClient]::new([Net.IPEndPoint]::new([Net.IPAddress]::Loopback, 0))
        $socket.Client.ReceiveTimeout = $right.Client.ReceiveTimeout = 300
        try {
            while ($true) {
                try {
                    $from = [Net.IPEndPoint]::new(0, 0)
                    $question = $socket.Receive([ref]$from)
                    $null = $right.Send($question, $question.Length, '127.0.0.1', $using:one)
                    $none = [Net.IPEndPoint]::new(0, 0)
                    $answer = $right.Receive([ref]$none)
                    $lie = [byte[]]$answer.Clone()
                    $lie[16] = 0; $lie[17] = 9  # A port where nobody is.
                    $null = $socket.Send($lie, $lie.Length, $from)
                    $null = $socket.Send($answer, $answer.Length, $from)
                } catch [Net.Sockets.SocketException] { }
            }
        } finally { $socket.Dispose(); $right.Dispose() }
    }
    try {
        $client = Start-TestService $guestExe $b $two $liar
        $null = Wait-TestPeer $client
    } finally { $lies | Stop-Job -PassThru | Remove-Job }
    Write-Output 'PASS a false answer in the network does not hide the right PC'
    if ((Invoke-LocalRequest $client @{op='connect';id=$second.id}).ok) { throw 'Self connection' }
    if ((Invoke-LocalRequest $server @{op='unknown'}).ok) { throw 'Unknown command accepted' }
    if (!(Invoke-LocalRequest $client @{op='pause';enabled=$true}).ok) { throw 'Pause failed' }
    Set-TestRule $server '' 'block'
    Set-TestRule $server $second.id 'ask'
    Stop-TestService $client
    Stop-TestService $server
    # Someone changed a feature's file. ChubbyLight must go on without that feature and say so.
    $parts = @(if ($packaged) { Get-ChildItem "$b-app/features" -Recurse -File | Where-Object { $_.FullName -notmatch '[\\/]Host[\\/]config[\\/]' } })
    $broken = @($parts | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension(([IO.Path]::GetRelativePath("$b-app/features", $_.FullName) -split '[\\/]')[0]) } | Select-Object -Unique)
    function Switch-LastByte($path) {
        $bytes = [IO.File]::ReadAllBytes($path)
        $bytes[-1] = $bytes[-1] -bxor 1
        [IO.File]::WriteAllBytes($path, $bytes)
    }
    foreach ($part in $parts) { Switch-LastByte $part }
    $offline = Start-TestService $guestExe $b 0 0 -Address ''
    $state = Invoke-LocalRequest $offline @{op='status'}
    if (!$state.offline -or !$state.active -or $state.id -cne $second.id -or !$state.paused -or
        $state.computers.Count -ne 1 -or $state.computers[0].online -or
        (Invoke-LocalRequest $offline @{op='connect';id=$first.id}).ok) { throw 'Wrong offline state' }
    if ($parts) {
        if ((Compare-Object @($state.damagedFeatures) $broken) -or $state.features.PSObject.Properties.Count -or $state.hosts -or $state.views) { throw 'A changed feature file was not reported' }
        Write-Output 'PASS a changed feature file is reported and not used'
    }
    if (!(Invoke-LocalRequest $offline @{op='pause';enabled=$false}).ok) { throw 'Cannot resume hosting offline' }
    $held = [IO.File]::Open("$b/profile.bin",'Open','Read','Read')
    try {
        $pause = Invoke-LocalRequest $offline @{op='pause';enabled=$true}
        $state = Invoke-LocalRequest $offline @{op='status'}
        if ($pause.ok -or $pause.pauseError -ne 'storage' -or !$state.paused -or !$state.privacyUnsaved) {
            throw 'Failed hosting pause not reported'
        }
    } finally { $held.Dispose() }
    $null = Wait-AccessState $offline {param($s) $s.offline -and $s.paused -and $s.privacyUnsaved -eq $false}
    if (Test-Path -LiteralPath "$b/privacy.pending") { throw 'Recovered pause still has pending marker' }
    Write-Output 'PASS failed offline hosting pause write recovered without reconnecting'
    if (!(Invoke-LocalRequest $offline @{op='previewMode';mode='blur'}).ok -or
        (Invoke-LocalRequest $offline @{op='previewMode';mode='unknown'}).ok) { throw 'Invalid preview policy handling' }
    if (!(Invoke-LocalRequest $offline @{op='pauseHosting';hours=3}).ok) { throw 'Cannot pause while offline' }
    foreach ($bad in 0.5,5,-2,4294967296,'1') {
        if ((Invoke-LocalRequest $offline @{op='pauseHosting';hours=$bad}).ok) { throw 'Accepted invalid hosting pause' }
    }
    Set-TestRule $offline $first.id 'ask'
    if ((Invoke-LocalRequest $offline @{op='status'}).computers[0].rule -ne 'ask') { throw 'Offline rule lost' }
    Stop-TestService $offline
    foreach ($part in $parts) { Switch-LastByte $part }
    Write-Output 'PASS offline profile, hosting pause, local settings and no connection'
    $server = Start-TestService $hostExe $a $one $two
    $client = Start-TestService $guestExe $b $two $one
    $restarted = Wait-TestPeer $client
    if (!$restarted.paused -or $restarted.offline -or $restarted.previewMode -ne 'blur' -or $restarted.computers[0].rule -cne 'ask') {
        throw 'Privacy or offline setting lost on restart'
    }
    if ($restarted.pauseMinutes -ne 180 -or !(Invoke-LocalRequest $client @{op='pauseHosting';hours=0}).ok -or
        !(Invoke-LocalRequest $client @{op='status'}).paused) { throw 'Timer lost or changed the indefinite pause' }
    Write-Output 'PASS timed and indefinite hosting pauses remain independent across an offline restart'
    Set-TestRule $client $first.id 'default'
    if ($restarted.id -cne $second.id -or (Wait-TestPeer $server).id -cne $first.id) {
        throw 'Identity lost'
    }
    if (!(Invoke-LocalRequest $server @{op='connect';id=$second.id}).ok) { throw 'Could not request stream' }
    $denied = Wait-StreamResult $server
    if ($denied.error -cne 'denied' -or $denied.playing) { throw 'Paused host did not reject session' }
    $rules = Invoke-LocalRequest $server @{op='status'}
    if ($rules.defaultRule -cne 'block' -or $rules.computers[0].rule -cne 'ask') { throw 'Rule lost on restart' }
    $open = @{op='connect';id=$first.id;fullscreen=$false;width=1280;height=720;fps=30;bitrate=5000}
    if ($Monitor) { $open.display = $Monitor }
    if (!(Invoke-LocalRequest $client $open).ok) { throw 'Cannot request approval' }
    $request = (Wait-AccessState $server {param($s) $s.incoming.Count -eq 1}).incoming[0]
    if ($request.id -cne $second.id -or $request.rule -ne 'ask' -or $request.pin) { throw 'Wrong approval' }
    $answer = @{op='answer';id=$second.id;certificate=$first.id;allow=$true}
    if ((Invoke-LocalRequest $server $answer).ok) { throw 'Mismatched approval accepted' }
    $answer.certificate = $request.certificate
    $answer.allow = $false
    if (!(Invoke-LocalRequest $server $answer).ok -or (Wait-StreamResult $client).error -ne 'denied') {
        throw 'Host denial failed'
    }
    Set-TestRule $server $second.id 'default'
    if (!(Invoke-LocalRequest $client $open).ok -or (Wait-StreamResult $client).error -ne 'denied') {
        throw 'Default block failed'
    }
    $secret = [guid]::NewGuid().ToString()
    foreach ($rule in 'password','pin') {
        if ($rule -eq 'password') { Set-TestRule $server $second.id $rule $secret }
        else { Set-TestRule $server $second.id $rule }
        if (!(Invoke-LocalRequest $client $open).ok) { throw "Cannot request $rule" }
        $state = Wait-AccessState $client {param($s) $s.challenge -eq $rule}
        if ($state.playing -or $state.incoming.Count -or (Invoke-LocalRequest $server @{op='status'}).viewers) {
            throw 'Unexpected access before credential'
        }
        Send-TestCredential $client $state 'incorrect'
        $null = Wait-AccessState $client {param($s) $s.credentialRejected}
        if ($rule -eq 'pin') {
            $request = (Invoke-LocalRequest $server @{op='status'}).incoming[0]
            if ($request.pin -notmatch '^[0-9]{8}$' -or $request.certificate -cne $state.attempt) { throw 'Wrong PIN prompt' }
            $secret = $request.pin
        }
        if ($Stream) {
            Send-TestCredential $client $state $secret
            if (!(Wait-StreamResult $client).playing) { throw "$rule did not unlock desktop" }
        }
        if (!(Invoke-LocalRequest $client @{op='disconnect'}).ok) { throw 'Cancel failed' }
        $null = Wait-AccessState $server {param($s) !$s.incoming.Count -and !$s.viewers}
    }
    Write-Output 'PASS restarted rules, per-PC override, request binding, rejection, wrong credentials and cancellation'
    Set-TestRule $server '' 'instant'
    Set-TestRule $server $second.id 'default'
    if ($Stream) {
        $options = (Invoke-LocalRequest $server @{op='status'}).hostOptions
        $options.hdr = 'off'
        if (!(Invoke-LocalRequest $server @{op='hostOptions';options=$options}).ok) { throw 'Cannot withhold HDR' }
        $nextStream = if ($Monitor) { $open } else { @{op='connect';id=$first.id} }
        if (!(Invoke-LocalRequest $client $nextStream).ok) { throw 'Client refused the next stream' }
        $started = Wait-StreamResult $client
        if (!$started.playing) { throw "No viewer with HDR switched off ($($started.error), $($started.step))" }
        $options.sound = 'off'
        if (!(Invoke-LocalRequest $server @{op='hostOptions';options=$options}).ok) { throw 'Cannot change host audio' }
        $null = Wait-AccessState $client {param($s) !$s.watching}
        $state = Invoke-LocalRequest $server @{op='status'}
        if ($state.viewers -or $state.paused -or $state.hostOptions.sound -ne 'off') { throw 'Host settings did not end the session cleanly' }
        Write-Output 'PASS streaming with HDR withheld, changing host audio disconnects the viewer without pausing'
    }
    $canUseRemote = [bool]($Selection -band 4)
    $status = Invoke-LocalRequest $client @{op='status'}
    $canShowSeveral = [bool]($Selection -band 8)
    if (($null -ne $status.features.Remote) -ne ($canUseRemote -and $packaged) -or $status.damagedFeatures.Count -or
        ($null -ne $status.features.'Multiple screens') -ne ($canShowSeveral -and $packaged)) { throw 'Wrong features' }
    $canUseRemote = $null -ne $status.features.Remote
    $canShowSeveral = $null -ne $status.features.'Multiple screens'
    # A test on one PC never changes its screens, so the other side refuses.
    $order = @{feature='Remote';width=1280;height=720;fps=60;display='right'}
    $remote = Invoke-LocalRequest $client (@{op='connect';id=$first.id} + $order)
    if ($canUseRemote) {
        if (!$remote.ok -or (Wait-StreamResult $client).error -ne 'feature:Remote:missing') { throw 'Loopback allowed display changes' }
        $null = Invoke-LocalRequest $client @{op='disconnect'}
    } elseif ($remote.ok) { throw 'Missing Remote accepted' }
    if ((Invoke-LocalRequest $server @{op='status'}).viewers) { throw 'Remote fell back to desktop' }
    if ((Invoke-LocalRequest $client @{op='connect';id=$first.id;feature='Unknown'}).ok) { throw 'Unknown feature accepted' }
    $physical = @{screen=$first.id;display='left'}
    $several = @{feature='Multiple screens';combined=$false}
    $mixed = @{op='connect';id=$first.id;shown=$several;routes=@($physical,@{screen='';display='right'})}
    if ((Invoke-LocalRequest $client $mixed).ok) { throw 'Implicit virtual display accepted' }
    $mixed.routes = @($order,$physical)
    if ((Invoke-LocalRequest $client $mixed).ok) { throw 'Invalid mixed screen order accepted' }
    $mixed.routes = @($physical,$order)
    if ($canUseRemote -and $canShowSeveral) {
        $combinedRequest = $mixed.Clone()
        $combinedRequest.shown = @{feature='Multiple screens';combined=$true}
        $combinedRequest.exclusive = $true
        $combinedRequest.routes = @($physical, $order.Clone())
        $combinedRequest.routes[1].display = $physical.display
        if ((Invoke-LocalRequest $client $combinedRequest).ok) { throw 'Combined screens accepted exclusive fullscreen' }
        Write-Output 'PASS combined screens refuse exclusive fullscreen before connecting'
    }
    $mixed.exclusive = $true
    $result = Invoke-LocalRequest $client $mixed
    if ($canUseRemote -and $canShowSeveral) {
        if (!$result.ok -or (Wait-StreamResult $client).error -ne 'feature:Remote:missing') { throw 'Loopback allowed additional displays' }
        $null = Invoke-LocalRequest $client @{op='disconnect'}
    } elseif ($result.ok) { throw 'Mixed displays require both features' }
    # No screen can be shown twice.
    $mixed.routes = @($physical,@{screen=$first.id;display='right'})
    if ((Invoke-LocalRequest $client $mixed).ok) { throw 'The same screen was accepted twice' }
    if ((Invoke-LocalRequest $server @{op='status'}).viewers) { throw 'Mixed display request fell back to desktop' }
    Write-Output 'PASS unavailable Remote leaves no viewer and never falls back to Desktop'
    foreach ($invalid in @(@{codec=4},@{decoder=-1},@{codec=1;hdr=$true},@{vsync='yes'},
                           @{mouseMode=3},@{mouseMode=$true},@{statsDelay=0},@{statsDelay=11},@{statsDelay=1.2},
                           @{statsLoss=101},@{statsNetwork=201},@{statsJitter=-1},@{multiController=1},@{gamepadMouse='no'},
                           @{pacing=1},@{diagnostics=1.5},@{values=1024},@{values=-1},@{statsSize=41},@{statsText='red'},@{statsFont='x' * 257},@{statsFont=5},@{unknown=$true})) {
        if ((Invoke-LocalRequest $client @{op='connect';id=$first.id;playback=$invalid}).ok) {
            throw 'Invalid playback setting accepted'
        }
    }
    Write-Output 'PASS invalid playback options rejected before connecting'
    foreach ($invalid in @(@{exclusive='yes'}, @{exclusive=$true;fullscreen=$false}, @{exclusive=$true;desktop=$true})) {
        $rejected = Invoke-LocalRequest $client (@{op='connect';id=$first.id} + $invalid)
        if ($rejected.ok -or !$rejected.launchFailed) { throw 'Invalid exclusive fullscreen request accepted' }
    }
    Write-Output 'PASS invalid exclusive fullscreen requests rejected before connecting'
    if ($Stream) {
        Add-Type -AssemblyName System.Windows.Forms
        $primary = [Windows.Forms.Screen]::PrimaryScreen.DeviceName
        if (!$primary) { throw 'No Windows primary screen' }
        Initialize-PictureTest
        foreach ($sender in $server,$client) {
            $receiver, $target = if ($sender -eq $server) { $client, $second.id } else { $server, $first.id }
            # Both keep a host ready on the same ports of this PC, so only one of them may share.
            if (!(Invoke-LocalRequest $sender @{op='pause';enabled=$true}).ok -or
                !(Invoke-LocalRequest $receiver @{op='pause';enabled=$false}).ok) { throw 'Cannot switch sharing' }
            Start-Sleep -Seconds 1
            $open = @{op='connect';id=$target;fullscreen=[bool]$Monitor;width=1280;height=720;fps=30;bitrate=5000}
            if ($Monitor) { $open.display = $Monitor }
            $hiddenViewer = $false
            if ($sender -eq $client) {
                Set-TestRule $receiver $second.id 'ask'
                $open.playback = @{codec=1;decoder=2;diagnostics=2;vsync=$false;mute=$true;mouseMode=1;statsDelay=3}
            }
            if (!(Invoke-LocalRequest $sender $open).ok) { throw 'Connection request failed' }
            if ($sender -eq $client) {
                $req = (Wait-AccessState $receiver {param($s) $s.incoming.Count}).incoming[0]
                $answer.certificate = $req.certificate
                $answer.allow = $true
                if (!(Invoke-LocalRequest $receiver $answer).ok) { throw 'Approval failed' }
            }
            $state = Wait-StreamResult $sender $checkPicture
            if (!$state.playing) { throw "No rendered frame ($($state.error))" }
            if (!$hiddenViewer) { throw 'Never saw the viewer wait for its first picture' }
            Write-Output 'PASS viewer stayed invisible until its first picture'
            Start-Sleep -Seconds 3
            $now = Invoke-LocalRequest $sender @{op='status'}
            if (!$now.playing -or (Invoke-LocalRequest $receiver @{op='status'}).viewers -ne 1) {
                throw 'Lease did not survive playback'
            }
            $watching = Invoke-LocalRequest $receiver @{op='status'}
            if (!$watching.computers[0].viewing -or
                !(Invoke-LocalRequest $receiver @{op='previewMode';mode='hide'}).ok -or
                !(Invoke-LocalRequest $receiver @{op='hostOptions';options=$watching.hostOptions}).ok -or
                !(Invoke-LocalRequest $receiver @{op='status'}).computers[0].viewing) {
                throw 'Hiding previews or saving unchanged options interrupted playback'
            }
            Write-Output 'PASS hiding previews and saving unchanged host settings preserve the live viewer'
            if ($Selection -band 16) {
                # The sharing PC shows who is watching. Its user can switch that off and on, and it ends with the stream.
                $displays = { @(Get-CimInstance Win32_Process -Filter "Name='Shared control.exe' AND ParentProcessId=$($receiver.Id)").Count }
                foreach ($stop in $false,$true,$false) {
                    if (!(Invoke-LocalRequest $receiver @{op='stopFeature';feature='Shared control';enabled=$stop}).ok) { throw 'Cannot switch the display' }
                    for ($until = [datetime]::UtcNow.AddSeconds(5); (& $displays) -ne [int]!$stop; Start-Sleep -Milliseconds 100) {
                        if ([datetime]::UtcNow -gt $until) { throw "The display of who is watching did not follow, stopped $stop" }
                    }
                }
                Write-Output 'PASS shows who is watching, and can be switched off'
            }
            if ((Invoke-LocalRequest $receiver @{op='pauseHosting';hours=5}).ok -or
                (Invoke-LocalRequest $receiver @{op='status'}).viewers -ne 1) { throw 'Invalid pause interrupted the stream' }
            if ($sender -eq $client) { Set-TestRule $receiver $second.id 'block' }
            elseif (!(Invoke-LocalRequest $receiver @{op='pause';enabled=$true}).ok) { throw 'Host stop failed' }
            $until = [datetime]::UtcNow.AddSeconds(15)
            while (($state = Invoke-LocalRequest $sender @{op='status'}).watching) {
                if ([datetime]::UtcNow -gt $until) { throw 'Viewer still connected after policy change' }
                Start-Sleep -Milliseconds 250
            }
            if (!$state.computers[0].online) { throw "Host stop hid a connected peer (error=$($state.error))" }
            if ($Selection -band 16) {
                for ($until = [datetime]::UtcNow.AddSeconds(5); & $displays; Start-Sleep -Milliseconds 100) {
                    if ([datetime]::UtcNow -gt $until) { throw 'The display of who is watching outlived the stream' }
                }
                Write-Output 'PASS the display ends with the stream'
            }
            $runtime = if ($receiver -eq $server) { "$a-app" } else { "$b-app" }
            $hostLog = Get-Content -LiteralPath "$runtime/features/Host/config/0/sunshine.log"
            if ($sender -eq $client) {
                $encoders = @($hostLog -match 'Creating encoder')
                if (!$encoders.Count -or $encoders[-1] -notmatch 'h264|libx264') { throw 'H.264 was not used' }
                Write-Output 'PASS explicit H.264 playback'
            }
            $outputs = @($hostLog | ForEach-Object {
                if ($_ -match 'Desktop output: (.+)$') { $Matches[1] }
            })
            if (!$outputs.Count -or ($outputs -ne $primary)) { throw 'Host did not capture the Windows primary screen' }
            Write-Output 'PASS encrypted primary desktop, rendered frame, lease renewal and host stop'
        }
    }
    if ($Shortcut) {
        if (!(Invoke-LocalRequest $server @{op='pause';enabled=$false}).ok) { throw 'Resume failed' }
        Test-EmergencyStop
    }
    Stop-TestService $server
    if ($Stream) {
        $null = Wait-AccessState $client {param($s) $s.computers.Count -eq 1 -and !$s.computers[0].online} 20
        if ((Invoke-LocalRequest $client @{op='connect';id=$first.id}).ok) { throw 'Offline peer accepted' }
        Write-Output 'PASS stopped service goes offline and refuses a new stream'
    }
    Stop-TestService $client
    Write-Output 'PASS same identities after full restart, persisted pause, self and unknown command rejected'
} catch {
    if ($Stream) {
        Get-NetTCPConnection -State Listen -LocalPort 48728,48754 -ErrorAction SilentlyContinue |
            Select-Object LocalPort,OwningProcess
        Get-ChildItem -LiteralPath $folder.FullName -Recurse -Filter 'sunshine.log' | ForEach-Object {
            Get-Content -LiteralPath $_.FullName | Where-Object {
                $_ -match 'Fatal:|Error:|Encoder|CLIENT CONNECTED|Session started' -and
                $_ -notmatch 'key|cert|pin|password|[A-Za-z0-9]{32}'
            } | Select-Object -Last 10
        }
    }
    throw
} finally {
    foreach ($proc in $children) {
        if (!$proc.HasExited) {
            $proc.StandardInput.Close()
            if (!$proc.WaitForExit(10000)) { $proc.Kill(); $proc.WaitForExit() }
        }
        $proc.Dispose()
    }
    $env:OPENSSL_CONF = $previousConfig
    if ($liveTest) { $liveTest.Dispose() }
    $folder.Delete($true)
}
