# PowerShell 7, on an unlocked desktop. Losing access must end a live stream at once, whatever ends the access.
# The viewing PC's service is frozen each time, so nothing but the sharing PC itself can end the picture.
# Nobody else on the network may get anything out of the host meanwhile.
param(
    [Parameter(Mandatory)][string]$Publisher,  # ChubbyLightSetup.exe from tests/packaging/New-TestPublisher.ps1
    [Parameter(Mandatory)][string]$Creator,    # PrepareHive.exe
    [string]$Monitor,                        # Keeps the viewer off the monitors in use
    [int]$Limit = 2000,                      # Milliseconds until the picture must be gone
    [switch]$Screens,                        # Two screens in one window. Needs two screens
    [switch]$Desktops                        # Only the stream on a Windows desktop of its own. It changes desktops, so nobody may use this PC
)
$ErrorActionPreference = 'Stop'
$publisherExe = (Resolve-Path -LiteralPath $Publisher).Path
$creatorExe = (Resolve-Path -LiteralPath $Creator).Path
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-end-')
$children = [Collections.Generic.List[Diagnostics.Process]]::new()
Add-Type -AssemblyName System.Windows.Forms
Add-Type -Namespace Test -Name Process -MemberDefinition @'
[DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr process);
[DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr process);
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
// The ID under which the sharing PC offers a screen.
public static string Screen(string device) {
    var info = new Display { size = Marshal.SizeOf<Display>() };
    for (int i = 0; EnumDisplayDevices(device, i, ref info, 1); i++)
        if ((info.flags & 1) != 0 && !String.IsNullOrEmpty(info.path))
            return Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(System.Text.Encoding.Unicode.GetBytes(info.path)));
    return null;
}
'@
# What the host really showed since the last stream began.
function Get-Shown($slot = 0) {
    $log = @(Get-Content "$folder/app/features/Host/config/$slot/sunshine.log")
    $begin = ($log | Select-String 'New streaming session started' | Select-Object -Last 1).LineNumber
    @($log | Select-Object -Skip $begin | ForEach-Object { if ($_ -match 'Desktop output: (.+)$') { $Matches[1] } } | Select-Object -Unique)
}
. "$PSScriptRoot/TestPc.ps1" -ReplySeconds 20 -PollMillis 150
function Start-Pc($app, $profile, $listen, $search, $address = '127.0.0.1', $port = 0) {
    Start-TestProgram "$app/ChubbyService.exe" 'run',$profile,$address,$port,$listen,$search
}
function Get-Answer($request, $certificate) {
    $handler = [Net.Http.HttpClientHandler]::new()
    $handler.UseProxy = $false
    $handler.ServerCertificateCustomValidationCallback = [Net.Http.HttpClientHandler]::DangerousAcceptAnyServerCertificateValidator
    if ($certificate) { $null = $handler.ClientCertificates.Add($certificate) }
    $client = [Net.Http.HttpClient]::new($handler)
    $client.Timeout = [TimeSpan]::FromSeconds(5)
    try { ([xml]$client.GetStringAsync("https://127.0.0.1:48728/$request").GetAwaiter().GetResult()).root.status_code }
    catch [Net.Http.HttpRequestException] { 'nothing' }
    finally { $client.Dispose() }
}
function Invoke-Ok($process, $command) { if (!(Send $process $command).ok) { throw "Refused: $($command.op)" } }

try {
    $liveTest = & "$PSScriptRoot/Reserve-StreamPorts.ps1"
    & $creatorExe prepare "$folder/a" "$folder/invitation" | Out-Host
    & $publisherExe --prepare 776 "$folder/ChubbyLight.exe" "$folder/invitation" | Out-Host
    # The host writes its key and log beside itself.
    foreach ($name in 'app','view') { & "$folder/ChubbyLight.exe" --install 776 "$folder/$name" | Out-Host; if ($LASTEXITCODE) { throw 'Installation failed' } }
    foreach ($name in 'a','b','c') { & "$folder/app/ChubbyService.exe" activate "$folder/$name" "$folder/invitation" | Out-Host }
    if ($LASTEXITCODE) { throw 'Cannot create the test Hive' }
    # Nobody is asked here.
    '{"rule":"instant","password":"","previews":"normal"}' | & "$folder/app/ChubbyService.exe" choose "$folder/a" | Out-Host
    $ports = Get-TestDiscoveryPort 2
    # Both would keep a host ready on the same ports of this PC. The viewing one doesn't share.
    foreach ($name in 'b','c') {
        $offline = Start-Pc "$folder/view" "$folder/$name" 0 0 ''
        Invoke-Ok $offline @{op='pause';enabled=$true}
        $offline.StandardInput.Close()
        if (!$offline.WaitForExit(10000)) { throw 'The viewing PC did not close' }
    }
    # A restarted service must be found where it was, as on a real PC.
    $listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $listener.Start(); $fixed = $listener.LocalEndpoint.Port; $listener.Stop()
    $script:sharing = Start-Pc "$folder/app" "$folder/a" $ports[0] $ports[1] '127.0.0.1' $fixed
    $viewing = Start-Pc "$folder/view" "$folder/b" $ports[1] $ports[0]
    $target = (Send $sharing @{op='status'}).id
    $guest = (Send $viewing @{op='status'}).id
    $open = @{op='connect';id=$target;fullscreen=[bool]$Monitor;width=1280;height=720;fps=30;bitrate=5000}
    if ($Monitor) { $open.display = $Monitor }

    if ($Screens) {
        $found = (Wait-State $viewing { param($s) $s.computers.Count -and $s.computers[0].screens.Count -ge 2 } 'No two screens').computers[0].screens
        $route = @{width=1280;height=720;fps=30;bitrate=5000;display=$Monitor}
        $open = @{op='connect';id=$target;fullscreen=$false;shown=@{feature='Multiple screens';combined=$true}
                  routes=@(($route + @{screen=$found[0].id}),($route + @{screen=$found[1].id}))}
    }
    # The host runs on from session to session, so each one must show its own screen.
    $null = Wait-State $viewing { param($s) $s.computers.Count -and $s.computers[0].online } 'The two PCs did not find each other'
    if ($Desktops) {
        Add-Type @'
using System; using System.Runtime.InteropServices;
[ComImport, Guid("a5cd92ff-29be-454c-8d04-d82879fb3f1b"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
interface IVirtualDesktops { [PreserveSig] int IsHere(IntPtr window, out bool here); [PreserveSig] int Which(IntPtr window, out Guid desktop); }
public static class TestDesktops {
    static readonly IVirtualDesktops all = (IVirtualDesktops)Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("aa509086-5ca9-4c25-8f95-589d3c07b48a")));
    public static bool Here(IntPtr window) => all.IsHere(window, out var here) == 0 && here;
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr window);
    [DllImport("user32.dll")] public static extern bool AllowSetForegroundWindow(int process);
    [DllImport("user32.dll")] static extern void keybd_event(byte key, byte scan, uint flags, UIntPtr extra);
    // Windows only lets a program do this that just had some input. This key means nothing.
    public static void Front(IntPtr window) { keybd_event(0xE8,0,0,UIntPtr.Zero); keybd_event(0xE8,0,2,UIntPtr.Zero); SetForegroundWindow(window); }
    public static void CloseDesktop() { foreach (byte key in new byte[] {0x5B,0x11,0x73}) keybd_event(key,0,0,UIntPtr.Zero); foreach (byte key in new byte[] {0x73,0x11,0x5B}) keybd_event(key,0,2,UIntPtr.Zero); }
}
'@
        function Get-Count { [int]((Get-ItemProperty 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\VirtualDesktops').VirtualDesktopIDs.Length / 16) }
        function New-Window($text) { $w = [Windows.Forms.Form]@{Text=$text; Width=500; Height=200; StartPosition='CenterScreen'}; $w.Show(); [TestDesktops]::Front($w.Handle); Wait-Here $w $true; $w }
        function Wait-Here($window, $wanted) {
            for ($until = [datetime]::UtcNow.AddSeconds(3); [TestDesktops]::Here($window.Handle) -ne $wanted; Start-Sleep -Milliseconds 20) { [Windows.Forms.Application]::DoEvents(); if ([datetime]::UtcNow -gt $until) { throw "'$($window.Text)' is $(if ($wanted) { 'not ' })on the desktop in front" } }
        }
        function Open-Stream {
            Invoke-Ok $viewing ($open + @{desktop=$true})
            $state = Wait-State $viewing { param($s) $s.playing -or $s.error } 'No picture'
            if (!$state.playing) { throw "No picture ($($state.error))" }
            Wait-Here $home_ $false
            $script:picture = (Get-Process -Id $state.streams[0].windows[0]).MainWindowHandle
            if (!$picture -or ![TestDesktops]::Here($picture) -or (Get-Count) -ne $count + 1) { throw 'The stream has no desktop of its own' }
        }
        $count = Get-Count
        $home_ = New-Window 'ChubbyLight'  # Stands for the launcher.
        Open-Stream
        'PASS a stream opens on a new desktop and goes there'
        $null = [TestDesktops]::AllowSetForegroundWindow(-1)
        Invoke-Ok $viewing @{op='disconnect'}
        $null = Wait-State $viewing { param($s) !$s.streams.Count } 'Still connected'
        Wait-Here $home_ $true
        if ((Get-Count) -ne $count) { throw 'The desktop is still there' }
        'PASS its end closes the desktop and leads back to where it began'

        Open-Stream
        [TestDesktops]::Front($home_.Handle); Wait-Here $home_ $true
        [TestDesktops]::Front($picture); Wait-Here $home_ $false
        [TestDesktops]::Front($home_.Handle); Wait-Here $home_ $true; $home_.Activate()
        $null = [TestDesktops]::AllowSetForegroundWindow(-1)
        Invoke-Ok $viewing @{op='disconnect'}
        $null = Wait-State $viewing { param($s) !$s.streams.Count } 'Still connected'
        Wait-Here $home_ $true
        if ((Get-Count) -ne $count) { throw 'The desktop is still there' }
        'PASS from another desktop, too'

        Open-Stream
        $other = New-Window 'Something else'
        [TestDesktops]::Front($picture)
        Invoke-Ok $sharing @{op='pause';enabled=$true}
        $null = Wait-State $viewing { param($s) !$s.streams.Count } 'Still connected'
        if ((Get-Count) -ne $count + 1 -or ![TestDesktops]::Here($other.Handle)) { throw 'A desktop with something else on it was closed' }
        $other.Close(); [TestDesktops]::CloseDesktop(); Start-Sleep -Milliseconds 500
        [TestDesktops]::Front($home_.Handle); Wait-Here $home_ $true
        if ((Get-Count) -ne $count) { throw 'The test left a desktop behind' }
        'PASS a desktop stays while something else is on it, also when the other PC ends the stream'
        $home_.Close()
        return
    }
    $all = [Windows.Forms.Screen]::AllScreens
    foreach ($screen in @($all | Where-Object { !$_.Primary } | Select-Object -First 1) + @($all | Where-Object Primary)) {
        $chosen = $open.Clone()
        $chosen.Remove('routes'); $chosen.Remove('shown')
        $chosen.screen = [Test.Process]::Screen($screen.DeviceName)
        $chosen.width = 1280; $chosen.height = 720; $chosen.fps = 30; $chosen.bitrate = 5000
        if ($Monitor) { $chosen.display = $Monitor }
        Invoke-Ok $viewing $chosen
        $state = Wait-State $viewing { param($s) $s.playing -or $s.error } 'No picture'
        $shown = Get-Shown
        if (!$state.playing -or "$shown" -ne $screen.DeviceName) { throw "Expected $($screen.DeviceName), got $shown $($state.error)" }
        "PASS shows $shown"
        Invoke-Ok $viewing @{op='disconnect'}
        $null = Wait-State $viewing { param($s) !$s.streams.Count } 'Still connected'
    }
    # Whatever a cancelled attempt leaves in the host must not hold up the next one.
    # A second screen starts its own host on first use. That is not what the times below are about.
    Invoke-Ok $viewing $open
    if (!(Wait-State $viewing { param($s) $s.playing -or $s.error } 'No picture').playing) { throw 'No picture' }
    $key = [Security.Cryptography.RSA]::Create(2048)
    $request = [Security.Cryptography.X509Certificates.CertificateRequest]::new('CN=Stranger', $key,
        [Security.Cryptography.HashAlgorithmName]::SHA256, [Security.Cryptography.RSASignaturePadding]::Pkcs1)
    $made = $request.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddDays(1))
    $stranger = [Security.Cryptography.X509Certificates.X509Certificate2]::new($made.Export('Pfx'))
    $launch = "launch?appid=1&corever=1&mode=1280x720x30&rikey=$('0' * 32)&rikeyid=1"
    foreach ($path in 'serverinfo','applist','pair?phrase=getservercert',$launch,'resume','cancel') {
        $answers = "$(Get-Answer $path $stranger), $(Get-Answer $path)"
        if ($answers -notin '401, nothing','nothing, nothing') { throw "The host answered a stranger's $path with $answers" }
    }
    # The host hangs up at once, so a refusal can get lost. Some of them must arrive, or it wasn't the host that refused.
    if ((1..20 | ForEach-Object { Get-Answer 'serverinfo' $stranger }) -notcontains '401') { throw 'The host never refused the stranger' }
    $plain = [Net.Sockets.TcpClient]::new()
    try { if ($plain.ConnectAsync('127.0.0.1', 48733).Wait(3000)) { throw 'The host also answers without encryption' } }
    catch [AggregateException],[Management.Automation.MethodInvocationException] { }
    finally { $plain.Dispose() }
    if (!(Send $viewing @{op='status'}).playing) { throw 'A stranger ended the stream' }
    'PASS strangers are turned away while somebody watches'
    Invoke-Ok $viewing @{op='disconnect'}
    $null = Wait-State $viewing { param($s) !$s.streams.Count } 'Still connected'
    # The host dies while it prepares the first picture. The viewer must still get one, from a new host.
    $first = @(Get-CimInstance Win32_Process -Filter "Name='ChubbyHost.exe' AND ParentProcessId=$($sharing.Id)").ProcessId
    if (!$first) { throw 'No host is ready' }
    Invoke-Ok $viewing $open
    Start-Sleep -Milliseconds 300
    if ((Send $viewing @{op='status'}).playing) { throw 'The picture came too early for this test' }
    Stop-Process -Id $first -Force
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $state = Wait-State $viewing { param($s) $s.playing -or $s.error } 'No picture'
    if (!$state.playing) { throw "No picture after the host failed ($($state.error))" }
    "PASS a host that fails before the first picture is replaced, picture after $($watch.ElapsedMilliseconds) ms"
    Invoke-Ok $viewing @{op='disconnect'}
    $null = Wait-State $viewing { param($s) !$s.streams.Count } 'Still connected'
    # A slow PC needs a while for its first picture. The service asks the other PC several times until then.
    Invoke-Ok $viewing $open
    Start-Sleep -Milliseconds 300
    $slowly = @(Get-CimInstance Win32_Process -Filter "Name='ChubbyLight.exe' AND ParentProcessId=$($viewing.Id)" | ForEach-Object { Get-Process -Id $_.ProcessId })
    if (!$slowly) { throw 'No viewer to slow down' }
    foreach ($viewer in $slowly) { $null = [Test.Process]::NtSuspendProcess($viewer.Handle) }
    Start-Sleep -Milliseconds 5500
    $early = Send $viewing @{op='status'}
    foreach ($viewer in $slowly) { $null = [Test.Process]::NtResumeProcess($viewer.Handle) }
    if ($early.playing -or $early.error -or !$early.streams.Count) { throw "The slow viewer was given up on ($($early.error))" }
    if (!(Wait-State $viewing { param($s) $s.playing -or $s.error } 'No picture').playing) { throw 'No picture on a slow PC' }
    'PASS a viewer that is slow to start still gets its picture'
    Invoke-Ok $viewing @{op='disconnect'}
    $null = Wait-State $viewing { param($s) !$s.streams.Count } 'Still connected'
    # Someone stops it before the first picture. The viewer must not come back by itself.
    Invoke-Ok $viewing $open
    Start-Sleep -Milliseconds 300
    Invoke-Ok $sharing @{op='stopSharing'}
    $state = Wait-State $viewing { param($s) $s.playing -or $s.error } 'No end'
    Start-Sleep -Seconds 2
    if ($state.playing -or (Send $viewing @{op='status'}).streams.Count -or (Send $sharing @{op='status'}).viewers) { throw 'The viewer came back after Stop sharing' }
    'PASS stopping before the first picture stays stopped'
    $times = [ordered]@{}
    foreach ($wait in 50,200,350,500,700,900,1200,1600) {
        Invoke-Ok $viewing $open
        Start-Sleep -Milliseconds $wait
        Invoke-Ok $viewing @{op='disconnect'}
        $watch = [Diagnostics.Stopwatch]::StartNew()
        Invoke-Ok $viewing $open
        $state = Wait-State $viewing { param($s) $s.playing -or $s.error } 'No picture'
        if (!$state.playing) { throw "Cancelled after $wait ms, then no picture ($($state.error))" }
        $times["$wait"] = $watch.ElapsedMilliseconds
        Invoke-Ok $viewing @{op='disconnect'}
    }
    $list = ($times.Keys | ForEach-Object { "$($times[$_])" }) -join ', '
    if ($times.Values | Where-Object { $_ -gt 8000 }) { throw "After a cancelled attempt the next picture took too long: $list ms" }
    "PASS cancelling at any moment, next picture after $list ms"
    if (!$Screens) {
        $second = Start-Pc "$folder/view" "$folder/c" 0 $ports[0]
        $null = Wait-State $second { param($s) $s.computers | Where-Object { $_.id -eq $target -and $_.online } } 'The third PC did not find the first'
        foreach ($pc in $viewing,$second) {
            Invoke-Ok $pc $open
            if (!(Wait-State $pc { param($s) $s.playing -or $s.error } 'No picture').playing) { throw 'No picture for one of two viewers' }
        }
        $views = foreach ($pc in $viewing,$second) { Get-Process -Id (Send $pc @{op='status'}).streams[0].windows[0] }
        $null = [Test.Process]::NtSuspendProcess($viewing.Handle)
        $watch = [Diagnostics.Stopwatch]::StartNew()
        Invoke-Ok $sharing @{op='setRule';id=$guest;rule='block';password=''}
        $ended = $views[0].WaitForExit(20000)
        $time = $watch.ElapsedMilliseconds
        $null = [Test.Process]::NtResumeProcess($viewing.Handle)
        Start-Sleep -Seconds 3
        if (!$ended -or $time -gt $Limit) { throw "Blocking one of two viewers took $time ms" }
        if ($views[1].HasExited -or !(Send $second @{op='status'}).playing) { throw 'Blocking one viewer ended the other' }
        "PASS blocking one of two viewers ends only that picture, after $time ms"
        Invoke-Ok $sharing @{op='setRule';id=$guest;rule='default';password=''}
        Invoke-Ok $second @{op='disconnect'}
        $second.StandardInput.Close()
        if (!$second.WaitForExit(15000)) { throw 'The third PC did not close' }
        $null = Wait-State $viewing { param($s) !$s.watching } 'Still connected'
    }
    $slow = @()
    function Test-Ending($what, [scriptblock]$action, [scriptblock]$restore) {
        $null = Wait-State $viewing { param($s) $s.computers | Where-Object { $_.id -eq $target -and $_.online } } 'The two PCs did not find each other'
        $null = Wait-State $sharing { param($s) $s.computers | Where-Object { $_.id -eq $guest -and $_.online } } 'The two PCs did not find each other'
        Invoke-Ok $viewing $open
        $state = Wait-State $viewing { param($s) $s.playing -or $s.error } 'No picture'
        if (!$state.playing) { throw "No picture ($($state.error))" }
        $views = @($state.streams[0].windows | ForEach-Object { Get-Process -Id $_ })
        if ($views.Count -ne $open.routes.Count + [int](!$open.routes)) { throw 'Wrong number of pictures' }
        Start-Sleep -Milliseconds 1500
        $null = [Test.Process]::NtSuspendProcess($viewing.Handle)
        try {
            $watch = [Diagnostics.Stopwatch]::StartNew()
            & $action
            $ended = !($views | Where-Object { !$_.WaitForExit(20000) })
            $time = $watch.ElapsedMilliseconds
        } finally { $null = [Test.Process]::NtResumeProcess($viewing.Handle) }
        $good = $ended -and $time -le $Limit
        "$($good ? 'PASS' : 'FAIL') $what ends the picture after $($ended ? "$time ms" : 'more than 20 s')"
        if (!$good) { $script:slow += $what }
        $null = Wait-State $viewing { param($s) !$s.watching } 'Still connected'
        if ($restore) { & $restore }
    }
    Test-Ending 'blocking the PC' { Invoke-Ok $sharing @{op='setRule';id=$guest;rule='block';password=''} } { Invoke-Ok $sharing @{op='setRule';id=$guest;rule='default';password=''} }
    Test-Ending 'an indefinite hosting pause' { Invoke-Ok $sharing @{op='pause';enabled=$true} } { Invoke-Ok $sharing @{op='pause';enabled=$false} }
    Test-Ending 'a timed hosting pause' { Invoke-Ok $sharing @{op='pauseHosting';hours=1} } { Invoke-Ok $sharing @{op='pauseHosting';hours=0} }
    Test-Ending 'Stop sharing' { Invoke-Ok $sharing @{op='stopSharing'} }
    Test-Ending 'a crash of the service' { $sharing.Kill() } { $script:sharing = Start-Pc "$folder/app" "$folder/a" $ports[0] $ports[1] '127.0.0.1' $fixed }
    Test-Ending 'removing the PC' {
        $revision = (Send $sharing @{op='status'}).hive.revision
        Invoke-Ok $sharing @{op='manage';command=@{op='remove';id=$guest;password='';revision=$revision}}
    }
    if ((Send $viewing $open).ok) {
        $state = Wait-State $viewing { param($s) $s.playing -or $s.error } 'No answer'
        if ($state.playing) { throw 'A removed PC could connect again' }
    }
    'PASS a removed PC cannot connect again'
    if ($slow) { throw "Too slow: $($slow -join ', ')" }
} finally {
    foreach ($process in $children) { if (!$process.HasExited) { $process.StandardInput.Close(); if (!$process.WaitForExit(15000)) { $process.Kill(); $process.WaitForExit() } }; $process.Dispose() }
    for ($i = 0; $i -lt 20 -and (Test-Path $folder.FullName); $i++) { try { $folder.Delete($true) } catch { Start-Sleep -Milliseconds 250 } }
    if ($liveTest) { $liveTest.Dispose() }
}
