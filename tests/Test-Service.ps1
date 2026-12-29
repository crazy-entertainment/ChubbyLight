# PowerShell 7, on an unlocked desktop. Installs a second copy named ChubbyLight-Test for the whole PC and removes it again.
# Windows asks for permission unless UAC is set to never notify. The regular installation stays untouched.
param(
    [Parameter(Mandatory)][string]$Installer,   # A household executable without an invitation, from ChubbyLightSetup.exe --prepare
    [Parameter(Mandatory)][string]$Creator,     # PrepareHive.exe
    [string]$Monitor,
    [int]$Selection = 1023,
    [switch]$Keep
)
$ErrorActionPreference = 'Stop'
$name = 'ChubbyLight-Test'
$program = "$env:ProgramFiles/$name/current"
$data = "$env:LOCALAPPDATA/$name"
$Installer = (Resolve-Path -LiteralPath $Installer).Path
$Creator = (Resolve-Path -LiteralPath $Creator).Path
$guest = "$([IO.Path]::GetTempPath())chubby-service-$PID"
$children = [Collections.Generic.List[Diagnostics.Process]]::new()

Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class Rights {
    [DllImport("kernel32.dll")] static extern IntPtr OpenProcess(uint access, bool inherit, int id);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr handle);
    [DllImport("advapi32.dll")] static extern bool OpenProcessToken(IntPtr process, uint access, out IntPtr token);
    [DllImport("advapi32.dll")] static extern bool GetTokenInformation(IntPtr token, int kind, byte[] data, int size, out int needed);
    // 8192 is a normal program, 12288 an administrator, 16384 Windows itself. -1 means this user may not even ask.
    public static int Level(int id) {
        IntPtr process = OpenProcess(0x1000, false, id), token;
        if (process == IntPtr.Zero) return -1;
        try {
            if (!OpenProcessToken(process, 8, out token)) return -1;
            var data = new byte[128];
            int needed;
            bool ok = GetTokenInformation(token, 25, data, data.Length, out needed);
            CloseHandle(token);
            return ok ? BitConverter.ToInt32(data, needed - 4) : -1;  // The level is the last part of the ID.
        } finally { CloseHandle(process); }
    }
}
'@
. "$PSScriptRoot/InstalledTest.ps1"
# Windows starts the service, and the service starts one worker in the user's session.
function Get-Worker {
    $parent = (Get-CimInstance Win32_Service -Filter "Name='$name'").ProcessId
    if (!$parent) { throw 'The service is not running' }
    @(Get-CimInstance Win32_Process -Filter "ParentProcessId=$parent")
}
# Both test PCs keep a host ready on the same ports. Pausing returns before that process exits.
function Suspend-TestHost($pc, $workerId) {
    if (!(Send $pc @{op='pause';enabled=$true}).ok) { throw 'Cannot pause hosting' }
    $until = [datetime]::UtcNow.AddSeconds(4)
    while (Get-CimInstance Win32_Process -Filter "Name='ChubbyHost.exe' AND ParentProcessId=$workerId") {
        if ([datetime]::UtcNow -ge $until) { throw 'The paused host did not release the streaming ports' }
        Start-Sleep -Milliseconds 100
    }
}
# The tool that an agent uses, spoken to as Claude Code does it.
function Use($agent, $tool, $values) {
    (Send $agent @{jsonrpc='2.0';id=1;method='tools/call';params=@{name=$tool;arguments=$values}}).result.content.text -join "`n"
}
function Assert($condition, $message) { if (!$condition) { throw "Failed: $message" }; "PASS $message" }

function Wait-Service($status, $seconds = 25) { (Get-Service $name).WaitForStatus($status, [TimeSpan]::FromSeconds($seconds)) }
if ((Test-Path $data) -or (Test-Path (Split-Path $program)) -or (Get-Service $name -ErrorAction SilentlyContinue)) { throw "Remove the leftover $name first" }
$liveTest = & "$PSScriptRoot/Reserve-StreamPorts.ps1"
try {
    & $Installer --install-system $Selection $name | Out-Host
    if ($LASTEXITCODE) { throw "Installation failed with $LASTEXITCODE" }
    $service = Get-CimInstance Win32_Service -Filter "Name='$name'"
    Assert ($service.StartName -eq 'LocalSystem' -and $service.StartMode -eq 'Manual' -and $service.State -eq 'Stopped') 'one service, started on demand'
    Assert (Test-Closed { Set-Content "$program/probe.txt" 'x' -ErrorAction Stop }) 'a normal program cannot change the installed files'
    if ($Selection -band 256) { Assert (Test-Closed { Get-ChildItem "$program/features/Host/config" -ErrorAction Stop }) 'a normal program cannot read the host key folder' }
    $identity = "$(Split-Path $program)/device"
    Assert (Test-Closed { Get-ChildItem $identity -ErrorAction Stop }) 'a normal program cannot read the identity of this PC'
    Assert (!(Test-Path "$program/household.bin")) 'no invitation in the program folder'
    $rules = @(Get-NetFirewallRule -Group $name)
    Assert ($rules.Count -eq 4 -and !($rules | Where-Object { $_.Direction -ne 'Inbound' -or ($_ | Get-NetFirewallAddressFilter).RemoteAddress -ne 'LocalSubnet' })) 'firewall rules for PCs in the same network only'
    Assert (Test-Path "HKLM:/SOFTWARE/Microsoft/Windows/CurrentVersion/Uninstall/$name") 'listed under installed apps'

    # Two PCs on loopback. The installed one is the host.
    $ports = Get-TestDiscoveryPort 2
    # As on real PCs, the service has the same port after each start.
    $socket = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0); $socket.Start(); $fixed = $socket.LocalEndpoint.Port; $socket.Stop()
    $binary = "\`"$($program.Replace('/','\'))\ChubbyService.exe\`" service $name 127.0.0.1 $fixed $($ports[0]) $($ports[1])"
    Invoke-Elevated 'sc.exe' "config $name binPath= `"$binary`""
    $null = New-Item -ItemType Directory $guest
    & $Creator prepare "$data/device" "$guest/invitation.bin" | Out-Host
    if ($LASTEXITCODE) { throw 'Cannot create the test Hive' }
    & "$program/ChubbyService.exe" activate "$data/device" "$guest/invitation.bin" | Out-Host
    # Whoever installed it brings the identity. Someone else who is at the PC first gets nothing.
    Invoke-TestChange ChangeOwner
    Start-Sleep 5
    Assert (Test-Path "$data/device/profile.bin") 'another Windows user cannot claim a new installation'
    Invoke-TestChange RestoreOwner
    for ($i = 0; $i -lt 60 -and (Test-Path "$data/device/profile.bin"); $i++) { Start-Sleep -Milliseconds 250 }
    Assert (!(Test-Path "$data/device/profile.bin")) 'and the one who installed it does'
    Invoke-Elevated 'net.exe' "stop $name"
    # The other PC is a copy without a service. It needs a folder it can write to.
    & $Installer --extract $Selection "$guest/app" | Out-Host
    Copy-Item -LiteralPath "$program/Runner.exe" "$guest/app"  # With the signed list, without which it uses no feature.
    & "$guest/app/ChubbyService.exe" activate "$guest/device" "$guest/invitation.bin" | Out-Host

    # Without its service an installed copy must say so. It once carried on with normal rights and lost UAC and the lock screen.
    Invoke-Elevated 'sc.exe' "config $name start= disabled"
    $alone = Start-Pc $program 'run',"$data/device"
    Assert ($alone.WaitForExit(20000) -and $alone.ExitCode -eq 3) 'an installed copy never runs without its service'
    Invoke-Elevated 'sc.exe' "config $name start= demand"

    $launcher = Start-Pc $program 'run',"$data/device"
    $first = Send $launcher @{op='status'}
    $worker = Get-Worker
    Assert ($first.ok -and (Get-Service $name).Status -eq 'Running') 'the launcher starts the service with normal rights'
    Assert ([Rights]::Level($launcher.Id) -eq 8192) 'the launcher side keeps normal rights'
    Assert ($worker.Count -eq 1 -and $worker[0].SessionId -eq (Get-Process -Id $PID).SessionId) 'one worker in the signed-in session'
    $viewer = Start-Pc "$guest/app" 'run',"$guest/device",'127.0.0.1','0',$ports[1],$ports[0]
    Suspend-TestHost $viewer $viewer.Id
    $null = Wait-State $viewer { param($s) $s.computers.Count -and $s.computers[0].online } 'The two PCs did not find each other'
    Assert (!(Test-Path "$data/device")) 'the PC takes over the identity of the user who set it up, and no copy stays where their programs can read it'
    # Both PCs have the clipboard of the user who runs this test. Leave it alone.
    if ($Selection -band 2) {
        $null = Wait-State $launcher { param($s) $s.computers.Count } 'Guest not found'
        foreach ($pc in $launcher,$viewer) { if (!(Send $pc @{op='allowFeature';feature='Copy and paste';id=(Send $pc @{op='status'}).computers[0].id;enabled=$false}).ok) { throw 'Copy and paste not switched off' } }
    }
    # Whoever sets a PC up is asked about each connection. Here nobody could answer.
    foreach ($pc in $launcher,$viewer) {
        if ((Send $pc @{op='status'}).defaultRule -cne 'ask' -or !(Send $pc @{op='setRule';id='';rule='instant';password=''}).ok) { throw 'Unexpected rule for new streams' }
    }
    $answer = Send $launcher @{op='inspect';file="$guest\invitation.bin"}
    Assert ($answer.purpose -in 'founder','member') 'the service says what an invitation would do on this PC'

    $open = @{op='connect';id=$first.id;fullscreen=[bool]$Monitor;width=1280;height=720;fps=30;bitrate=5000}
    if ($Monitor) { $open.display = $Monitor }
    if (!(Send $viewer $open).ok) { throw 'Connection refused' }
    $state = Wait-State $viewer { param($s) $s.playing -or $s.error } 'No picture'
    Assert $state.playing ("picture from the host of the Windows service $($state.error)".Trim())
    $hosts = @(Get-CimInstance Win32_Process -Filter "Name='ChubbyHost.exe'" | Where-Object ParentProcessId -eq $worker[0].ProcessId)
    Assert ($hosts.Count -eq 1 -and [Rights]::Level($hosts[0].ProcessId) -in -1,16384) 'the host has the rights of Windows itself'

    # The service also watches. Its viewer decodes data from another PC and must stay an ordinary program.
    if (!(Send $viewer @{op='disconnect'}).ok) { throw 'Disconnect failed' }
    $null = Wait-State $viewer { param($s) !$s.watching } 'Still connected'
    $second = Send $viewer @{op='status'}
    $null = Wait-State $launcher { param($s) $s.computers.Count -and $s.computers[0].online } 'Guest not found'
    $open.id = $second.id
    Suspend-TestHost $launcher $worker[0].ProcessId
    Assert (!(Get-Process -Id $hosts[0].ProcessId -ErrorAction SilentlyContinue)) 'pausing hosting closes the host of the Windows service'
    if (!(Send $viewer @{op='pause';enabled=$false}).ok) { throw 'Cannot resume guest hosting' }
    if (!(Send $launcher $open).ok) { throw 'Connection from the service refused' }
    $null = Wait-State $launcher { param($s) $s.playing -or $s.error } 'No picture'
    $state = Send $launcher @{op='status'}
    Assert $state.playing "the service opens a stream $($state.error)".Trim()
    $view = @($state.streams[0].windows)
    Assert ($view.Count -and [Rights]::Level([int]$view[0]) -eq 8192) 'its viewer is an ordinary program'

    if ($Selection -band 1) {
        $agent = Start-TestProgram "$guest/app/features/AI agents.exe" '--installation',(Split-Path -Leaf $guest)
        $text = Use $agent computers @{}
        Assert ($text -match "doesn't let AI agents") "nobody may work on this PC at first ($text)"
        if (!(Send $launcher @{op='allowFeature';feature='AI agents';id=$second.id;enabled=$true}).ok) { throw 'Permission not saved' }
        $text = Use $agent run @{pc=$first.name;wait=2;command='$PID; Start-Sleep 60';summary='Testing the connection'}
        $work = @((Send $launcher @{op='status'}).channels.working | Where-Object { $_.peer -eq $second.id -and $_.feature -eq 'AI agents' })
        Assert ($work.Count -eq 1 -and $work[0].action -eq 'run' -and $work[0].summary -ceq 'Testing the connection') 'the notification has the task summary separate from the command'
        $command = [int]([regex]::Match($text, '(?m)^(\d+)\s*$').Groups[1].Value)
        $parent = (Get-CimInstance Win32_Process -Filter "ProcessId=$command").ParentProcessId
        Assert ([Rights]::Level($command) -eq 8192 -and [Rights]::Level($parent) -eq 8192 -and (Get-Process -Id $command).SessionId -eq (Get-Process -Id $PID).SessionId) 'what an agent does here has the normal rights of the user'
        $diary = "$(Split-Path $program)/device/activity.log"
        $hidden = try { $null = [IO.File]::ReadAllText($diary); $false } catch [UnauthorizedAccessException] { $true } catch { $false }
        $entry = (Send $launcher @{op='status'}).channels.entries[-1]
        Assert ($entry.action -ceq 'run' -and $entry.summary -ceq $work[0].summary) 'the activity title matches the notification'
        Assert ($hidden -and $entry.text -match 'Start-Sleep 60') 'it is written down where a normal program cannot change it'
        if (!(Send $launcher @{op='stopFeature';feature='AI agents';enabled=$true}).ok) { throw 'Cannot stop agents' }
        Assert (!(Get-Process -Id $command,$parent -ErrorAction SilentlyContinue)) 'and Stop ends it at once'
        $agent.StandardInput.Close()
    }

    $launcher.StandardInput.Close()
    if (!$launcher.WaitForExit(20000)) { throw 'The launcher side did not close' }
    (Get-Service $name).WaitForStatus('Stopped', [TimeSpan]::FromSeconds(20))
    Assert (!(Get-Process -Id $worker[0].ProcessId -ErrorAction SilentlyContinue)) 'closing the launcher ends the service and its streams'
    Assert (!(Get-CimInstance Win32_Process -Filter "Name='ChubbyHost.exe'" | Where-Object ParentProcessId -eq $worker[0].ProcessId)) 'no host is left behind'
    $again = Start-Pc $program 'run',"$data/device"
    Assert ((Send $again @{op='status'}).id -eq $first.id) 'a second start works and keeps the identity'
    if ($Selection -band 1) {
        $saved = (Send $again @{op='status'}).channels.entries[-1]
        Assert ($saved.summary -ceq $entry.summary -and $saved.action -ceq 'run' -and $saved.text -ceq $entry.text) 'the title and command survive a restart'
    }
    $again.Kill()
    Wait-Service Stopped
    Assert $true 'without "Start with Windows", a crashed launcher leaves nothing running'

    # With "Start with Windows" this PC is reachable without the launcher, as before a sign-in.
    $again = Start-Pc $program 'run',"$data/device"
    Suspend-TestHost $viewer $viewer.Id
    if (!(Send $again @{op='startup';enabled=$true}).ok -or !(Send $again @{op='pause';enabled=$false}).ok) { throw 'Cannot change the start' }
    Assert ((Get-CimInstance Win32_Service -Filter "Name='$name'").StartMode -eq 'Auto') 'the launcher makes the service start with Windows'
    $again.Kill()
    Start-Sleep 2
    $worker = Get-Worker
    $open.id = $first.id
    $null = Wait-State $viewer { param($s) $s.computers.Count -and $s.computers[0].online } 'Host not found'
    if (!(Send $viewer $open).ok) { throw 'Connection refused' }
    $state = Wait-State $viewer { param($s) $s.playing -or $s.error } 'No picture'
    Assert $state.playing "after a crash of the launcher the PC is still reachable $($state.error)".Trim()
    $again = Start-Pc $program 'run',"$data/device"
    $state = Send $again @{op='status'}
    Assert ($state.id -eq $first.id -and $state.viewers -eq 1 -and (Get-Worker)[0].ProcessId -eq $worker[0].ProcessId) 'a new launcher finds everything as it was'
    # Asking needs someone who answers. With the window closed nobody gets in.
    if (!(Send $viewer @{op='disconnect'}).ok -or !(Send $again @{op='setRule';id='';rule='ask';password=''}).ok) { throw 'Cannot set the rule' }
    $again.StandardInput.Close()
    if (!$again.WaitForExit(20000)) { throw 'The launcher side did not close' }
    $null = Wait-State $viewer { param($s) !$s.streams.Count -and $s.computers[0].online } 'Host not found'
    $state = if ((Send $viewer $open).ok) { Wait-State $viewer { param($s) $s.playing -or $s.error } 'No answer' } else { Send $viewer @{op='status'} }
    Assert (!$state.playing -and !$state.streams.Count) "a PC that asks lets nobody in while its window is closed ($($state.error))"
    $again = Start-Pc $program 'run',"$data/device"
    if (!(Send $again @{op='setRule';id='';rule='instant';password=''}).ok) { throw 'Cannot set the rule' }
    if (!(Send $viewer $open).ok) { throw 'Connection refused' }
    if (!(Wait-State $viewer { param($s) $s.playing -or $s.error } 'No picture').playing) { throw 'No stream to end' }
    $again.StandardInput.WriteLine('{"op":"quit"}')
    Wait-Service Stopped
    $null = Wait-State $viewer { param($s) !$s.streams.Count } 'Still connected'
    Assert $true 'Quit ends the service and its streams'
    Start-Service $name
    # The other PC counts it as online for a while anyway. Wait until its host is there.
    for ($i = 0; $i -lt 300 -and !(Get-CimInstance Win32_Process -Filter "Name='ChubbyHost.exe' AND ParentProcessId=$(@(Get-Worker).ProcessId + 0)"); $i++) { Start-Sleep -Milliseconds 100 }
    Start-Sleep 4
    if (!(Send $viewer $open).ok) { throw 'Connection refused' }
    $state = Wait-State $viewer { param($s) $s.playing -or $s.error } 'No picture'
    Assert $state.playing "started by Windows, the PC is reachable without a launcher $($state.error)".Trim()
    $worker = Get-Worker
    Invoke-Elevated 'taskkill.exe' "/f /pid $($worker[0].ProcessId)"
    for ($i = 0; $i -lt 100 -and !($next = @(Get-Worker)).Count; $i++) { Start-Sleep -Milliseconds 100 }
    $null = Wait-State $viewer { param($s) !$s.streams.Count } 'Still connected'
    $state = $null
    for ($i = 0; $i -lt 8 -and !$state.playing; $i++) {
        Start-Sleep 2
        if ((Send $viewer $open).ok) { $state = Wait-State $viewer { param($s) $s.playing -or $s.error } 'No picture' }
    }
    Assert ($next.Count -eq 1 -and $next[0].ProcessId -ne $worker[0].ProcessId -and $state.playing) 'the service replaces a crashed worker, and the PC is reachable again'
    # An update must not leave a PC behind that others count on, and an agent on this PC may have its tool open meanwhile.
    if ($Selection -band 1) {
        $agent = Start-TestProgram "$program/features/AI agents.exe"
        if ((Use $agent computers @{}) -notmatch [regex]::Escape($first.name)) { throw 'The tool of the installed copy does not work' }
    }
    & $Installer --install-system $Selection $name | Out-Host
    if ($LASTEXITCODE) { throw 'The update failed' }
    if ($Selection -band 1) {
        Assert (!$agent.HasExited -and (Use $agent computers @{}) -match [regex]::Escape($first.name) -and (Test-Path "$program/features/AI agents.exe")) 'an agent keeps its tool across an update'
        Assert ((Send $viewer @{op='status'}).ok) 'and the other PC goes on'
    }
    $again = Start-Pc $program 'run',"$data/device"
    Assert ((Get-Service $name).Status -eq 'Running' -and (Send $again @{op='status'}).id -eq $first.id) 'after an update the service runs again, with the same identity'
    $again.StandardInput.Close()
    if (!$again.WaitForExit(20000)) { throw 'The launcher side did not close' }

    # Another Windows user, as far as the service can tell.
    Invoke-TestChange ChangeOwner
    $strange = Start-Pc $program 'run',"$data/device"
    Assert ($strange.WaitForExit(5000) -and $strange.ExitCode -eq 3) 'the launcher of another Windows user is turned away at once'
    $gone = Wait-State $viewer { param($s) !($s.computers.Count -and $s.computers[0].online) } 'The PC still shares' 40
    Assert $true 'and while they are at the PC it shares nothing'
    Invoke-TestChange RestoreOwner
    $again = Start-Pc $program 'run',"$data/device"
    if (!(Send $again @{op='startup';enabled=$false}).ok) { throw 'Cannot change the start' }
    Assert ((Get-CimInstance Win32_Service -Filter "Name='$name'").StartMode -eq 'Manual') 'and the launcher takes it back'
    $again.StandardInput.Close()
    Wait-Service Stopped
} finally {
    foreach ($process in $children) { if (!$process.HasExited) { try { $process.StandardInput.Close() } catch { }; if (!$process.WaitForExit(12000)) { $process.Kill() } } }
    if (!$Keep) {
        if (Test-Path "$program/Runner.exe") {
            $outside = "$guest-Runner.exe"
            Copy-Item "$program/Runner.exe" $outside
            $refused = Start-Elevated $outside "--remove-system $Selection $name"
            Remove-Item $outside
            Assert ($refused -and (Test-Path "$program/Runner.exe")) 'removal with administrator rights only runs from the protected folder'
            # A program that works in the folder keeps Windows from removing it. The next try must still work.
            $busy = Start-Process cmd.exe -ArgumentList '/c ping -n 60 127.0.0.1' -WorkingDirectory "$program/client" -WindowStyle Hidden -PassThru
            Start-Sleep -Milliseconds 500
            $failed = Start-Elevated "$program/Runner.exe" "--remove-system $Selection $name"
            Get-CimInstance Win32_Process -Filter "ParentProcessId=$($busy.Id)" | ForEach-Object { Stop-Process -Id $_.ProcessId -Force }
            $busy.WaitForExit()
            Assert ($failed -and (Test-Path "$program/Runner.exe")) 'a removal that got stuck can be repeated'
            # As a user does it in Windows' app list: with a question first. What a feature wanted to do at the next sign-in happens right away.
            Add-Type 'using System;using System.Text;using System.Runtime.InteropServices;public static class Question{delegate bool Each(IntPtr w,IntPtr p);[DllImport("user32.dll")]static extern bool EnumWindows(Each e,IntPtr p);[DllImport("user32.dll")]static extern uint GetWindowThreadProcessId(IntPtr w,out uint id);[DllImport("user32.dll",CharSet=CharSet.Unicode)]static extern int GetClassName(IntPtr w,StringBuilder s,int n);[DllImport("user32.dll")]static extern bool PostMessage(IntPtr w,uint m,IntPtr a,IntPtr b);public static bool Yes(int process){bool found=false;EnumWindows((w,p)=>{uint id;GetWindowThreadProcessId(w,out id);var s=new StringBuilder(9);GetClassName(w,s,9);if(id==process&&s.ToString()=="#32770")found=PostMessage(w,0x111,(IntPtr)1,IntPtr.Zero);return !found;},IntPtr.Zero);return found;}}'
            $later = 'HKCU:/Software/Microsoft/Windows/CurrentVersion/RunOnce'
            $owes = Test-Path "$program/features/Microphone.exe"
            if ($owes) { Set-ItemProperty $later $name "`"$((Get-Item $program).FullName)\features\Microphone.exe`" --check" }
            $removal = Start-Process "$program/Runner.exe" "--uninstall-system $Selection $name" -PassThru
            for ($i = 0; $i -lt 100 -and ![Question]::Yes($removal.Id); ++$i) { Start-Sleep -Milliseconds 100 }
            Assert ($removal.WaitForExit(90000) -and !$removal.ExitCode -and !(Test-Path "$program/Runner.exe")) 'the user is asked once, and then it is gone'
            if ($owes) {
                Assert (!(Get-ItemProperty $later).$name -and !(Test-Path "$env:TEMP/ChubbyLight-*-*.exe")) 'what a feature still had to put back is done'
            }
        }
        Remove-Item -Recurse -Force $data, $guest -ErrorAction SilentlyContinue
    }
    $liveTest.Dispose()
}
if (!$Keep) {
    # A PC without its identity would be a stranger to its Hive after a new installation.
    Assert ("$((Get-ChildItem "$env:ProgramFiles/$name" -Force).Name)" -eq 'device') 'removal keeps the identity of this PC'
    $waiting = (Get-ItemProperty 'HKLM:/SYSTEM/CurrentControlSet/Control/Session Manager').PendingFileRenameOperations
    foreach ($file in Get-ChildItem $env:ProgramFiles -Filter "$name-removed-*.exe") {
        Assert ($waiting | Where-Object { $_.EndsWith("\??\$($file.FullName)") }) 'the last program file goes with the next restart'
    }
    Invoke-TestChange Cleanup
    Assert (!(Test-Path "$env:ProgramFiles/$name") -and !(Get-Service $name -ErrorAction SilentlyContinue) -and
            !(Get-NetFirewallRule -Group $name -ErrorAction SilentlyContinue) -and
            !(Test-Path "HKLM:/SOFTWARE/Microsoft/Windows/CurrentVersion/Uninstall/$name")) 'and leaves nothing else behind'
}
