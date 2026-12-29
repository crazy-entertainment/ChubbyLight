# PowerShell 7. PCs of one Hive on loopback, without streaming: what happens when the network or another PC fails, and how a PC
# reaches one that its search doesn't find.
param(
    [Parameter(Mandatory)][string]$Executable,  # ChubbyService.exe
    [Parameter(Mandatory)][string]$Creator      # PrepareHive.exe
)
$ErrorActionPreference = 'Stop'
$creatorExe = (Resolve-Path -LiteralPath $Creator).Path
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-net-')
# The service writes the host's settings beside itself.
$null = New-Item -ItemType Directory "$folder/app"
$exe = (Copy-Item -LiteralPath $Executable -Destination "$folder/app" -PassThru).FullName
foreach ($library in 'libcrypto-3-x64.dll','libssl-3-x64.dll','vcruntime140.dll') { Copy-Item -LiteralPath "$(Split-Path (Resolve-Path -LiteralPath $Executable))/$library" -Destination "$folder/app" }
# Stands in for the signed list of an installation that can watch other PCs. No viewer ever starts here.
$null = New-Item -ItemType Directory "$folder/app/features/Viewer"
Set-Content -LiteralPath "$folder/app/features/Viewer/Viewer.dll" -Value 'stand-in'
[IO.File]::WriteAllText("$folder/runner.cs", 'class Runner { static void Main() { System.Console.WriteLine("+features/Viewer/Viewer.dll"); } }')
& "$env:WINDIR/Microsoft.NET/Framework64/v4.0.30319/csc.exe" /nologo "/out:$folder\app\Runner.exe" "$folder\runner.cs"
$children = [Collections.Generic.List[Diagnostics.Process]]::new()

Add-Type @'
using System;
using System.Net;
using System.Net.Sockets;
using System.Runtime.InteropServices;
using System.Threading;
// Passes discovery on like a router, until it loses every broadcast.
public sealed class Router : IDisposable {
    readonly UdpClient outside = new(new IPEndPoint(IPAddress.Loopback, 0));
    readonly IPEndPoint target;
    public volatile bool Losing;
    public int Port => ((IPEndPoint)outside.Client.LocalEndPoint).Port;
    public Router(int port) {
        target = new IPEndPoint(IPAddress.Loopback, port);
        new Thread(Run) { IsBackground = true }.Start();
    }
    void Run() {
        try {
            for (;;) {
                var from = new IPEndPoint(IPAddress.Any, 0);
                var query = outside.Receive(ref from);
                if (Losing) continue;
                using var inside = new UdpClient(new IPEndPoint(IPAddress.Loopback, 0));
                inside.Client.ReceiveTimeout = 500;
                inside.Send(query, query.Length, target);
                try { var other = new IPEndPoint(IPAddress.Any, 0); var answer = inside.Receive(ref other); outside.Send(answer, answer.Length, from); }
                catch (SocketException) { }
            }
        } catch (Exception) { }
    }
    public void Dispose() => outside.Dispose();
    [DllImport("ntdll.dll")] public static extern int NtSuspendProcess(IntPtr process);
    [DllImport("ntdll.dll")] public static extern int NtResumeProcess(IntPtr process);
}
'@
. "$PSScriptRoot/TestPc.ps1" -ReplySeconds 20
function Start-Pc($profile, $listen, $search) {
    Start-TestProgram $exe 'run',$profile,'127.0.0.1','0',$listen,$search
}
function Test-Online { $status = Send $guest @{op='status'}; @($status.computers | Where-Object online).Count -eq 1 }
function Assert($condition, $message) { if (!$condition) { throw "Failed: $message" }; "PASS $message" }

$router = $null
try {
    $liveTest = & "$PSScriptRoot/Reserve-StreamPorts.ps1"
    & $creatorExe prepare "$folder/a" "$folder/invitation" | Out-Host
    foreach ($name in 'a','b','c') { & $exe activate "$folder/$name" "$folder/invitation" | Out-Host }
    if ($LASTEXITCODE) { throw 'Cannot create the test Hive' }
    $port, $far = Get-TestDiscoveryPort 2
    $router = [Router]::new($port)
    $sharing = Start-Pc "$folder/a" $port 0
    $guest = Start-Pc "$folder/b" 0 $router.Port
    for ($i = 0; $i -lt 80 -and !(Test-Online); $i++) { Start-Sleep -Milliseconds 250 }
    if (!(Test-Online)) { throw 'The two PCs did not find each other' }

    # The guest is behind a hotspot of the first PC. Its search ends there, but the first PC knows who else is in the house.
    $third = Start-Pc "$folder/c" $far $port
    $sharing.StandardInput.Close()
    if (!$sharing.WaitForExit(15000)) { throw 'The first PC did not close' }
    $sharing = Start-Pc "$folder/a" $port $far
    function Get-Others { @((Send $guest @{op='status'}).computers | Where-Object online) }
    for ($i = 0; $i -lt 100 -and (Get-Others).Count -lt 2; $i++) { Start-Sleep -Milliseconds 250 }
    Assert ((Get-Others).Count -eq 2) 'a PC behind a hotspot reaches one that only the PC with the hotspot can see'
    $third.StandardInput.Close()
    $null = $third.WaitForExit(15000)
    for ($i = 0; $i -lt 120 -and (Get-Others).Count -gt 1; $i++) { Start-Sleep -Milliseconds 250 }
    Assert ((Get-Others).Count -eq 1) 'and it is gone when that one leaves'

    # Access needs contact within 16 seconds, so this once ended healthy streams.
    $router.Losing = $true
    $end = [datetime]::UtcNow.AddSeconds(24)
    $lost = $false
    while ([datetime]::UtcNow -lt $end) { if (!(Test-Online)) { $lost = $true; break }; Start-Sleep -Milliseconds 500 }
    Assert (!$lost) 'a PC stays online while every broadcast is lost'

    # The other PC freezes: its connections stay open and nothing answers.
    $id = ((Send $guest @{op='status'}).computers | Where-Object online).id
    if ([Router]::NtSuspendProcess($sharing.Handle)) { throw 'Could not suspend the test PC' }
    if (!(Send $guest @{op='connect';id=$id}).ok) { throw 'Connection not started' }
    Start-Sleep -Milliseconds 300
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $disconnected = Send $guest @{op='disconnect'}
    $paused = Send $guest @{op='pause';enabled=$true}
    $watch.Stop()
    Assert ($disconnected.ok -and $paused.ok) 'both Disconnect and Pause hosting succeed'
    Assert ($watch.ElapsedMilliseconds -lt 700) "Disconnect and Pause hosting respond while the other PC hangs ($($watch.ElapsedMilliseconds) ms)"
    Assert (Send $guest @{op='connect';id=$id}).ok 'a new attempt can start before the old one has ended'
    Assert (Send $guest @{op='disconnectAll'}).ok 'the second connection can also be cancelled'
    if ([Router]::NtResumeProcess($sharing.Handle)) { throw 'Could not resume the test PC' }
    # Poll during teardown, as the launcher does. The viewer still has to notify companions.
    $end = [datetime]::UtcNow.AddSeconds(10)
    do { $state = Send $guest @{op='status'} } while ($state.watching -and [datetime]::UtcNow -lt $end)
    Assert ($state.ok -and !$state.watching -and (Send $guest @{op='status'}).ok) 'the launcher stays responsive as cancelled viewers exit'
    $guest.StandardInput.Close()
    Assert ($guest.WaitForExit(15000) -and !$guest.ExitCode) 'the service still closes cleanly'
} finally {
    if ($router) { $router.Dispose() }
    foreach ($process in $children) { if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }; $process.Dispose() }
    $folder.Delete($true)
    if ($liveTest) { $liveTest.Dispose() }
}
