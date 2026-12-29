# PowerShell 7. A PC follows its Hive to another version and back. It installs a copy of its own for the whole PC and removes it again. The regular
# installation stays untouched, nothing is streamed and no window opens. Windows asks for permission unless UAC is set to never notify.
param(
    # Household executables without an invitation, from ChubbyLightSetup.exe --prepare. The first three are signed with the same key.
    [Parameter(Mandatory)][string]$Installer,
    [Parameter(Mandatory)][string]$Next,
    [Parameter(Mandatory)][string]$Broken,      # Its service doesn't start.
    [Parameter(Mandatory)][string]$Stranger,    # From another publisher.
    [Parameter(Mandatory)][string]$Creator,     # PrepareHive.exe
    [int]$Selection = 1023
)
$ErrorActionPreference = 'Stop'
$name = 'ChubbyLight-Follow'
$base = "$env:ProgramFiles/$name"
$program = "$base/current"
$data = "$env:LOCALAPPDATA/$name"
$guest = "$([IO.Path]::GetTempPath())chubby-updates-$PID"
$Installer, $Next, $Broken, $Stranger, $Creator = $Installer, $Next, $Broken, $Stranger, $Creator | ForEach-Object { (Resolve-Path -LiteralPath $_).Path }
$children = [Collections.Generic.List[Diagnostics.Process]]::new()

function Assert($condition, $message) { if (!$condition) { throw "Failed: $message" }; "PASS $message" }
. "$PSScriptRoot/InstalledTest.ps1"
# Runs one of our programs to its end and gives what it said.
function Get-Answer($file, $arguments, $seconds = 60) {
    $info = [Diagnostics.ProcessStartInfo]::new($file)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $true
    foreach ($value in $arguments) { $info.ArgumentList.Add($value) }
    $process = [Diagnostics.Process]::Start($info)
    $answer = $process.StandardOutput.ReadToEndAsync()
    if (!$process.WaitForExit($seconds * 1000)) { $process.Kill(); throw "$file takes too long" }
    $answer.Result.Trim()
}
function Get-Version($file, $question) {
    $words = ((Get-Answer $file $question) -split '\s*\n')[0].TrimStart('=') -split ' '
    [ordered]@{list=$words[0]; features=[int]$words[1]; built=[long]$words[2]}
}
# What a program with the normal rights of the user can ask of the installed service.
function Install($file) {
    $pipe = [IO.Pipes.NamedPipeClientStream]::new('.', "ChubbyLight.Features.$name", 'InOut')
    try {
        $pipe.Connect(10000)
        $bytes = [Text.Encoding]::UTF8.GetBytes((@{install=$file} | ConvertTo-Json -Compress) + "`n")
        $pipe.Write($bytes, 0, $bytes.Length)
        [IO.StreamReader]::new($pipe).ReadLine() | ConvertFrom-Json
    } finally { $pipe.Dispose() }
}
# An installation sets the service up as on a real PC. The two PCs of this test only talk on loopback.
function Set-Loopback {
    Invoke-Elevated 'cmd.exe' "/c net stop $name & sc config $name binPath= `"\`"$($program.Replace('/','\'))\ChubbyService.exe\`" service $name 127.0.0.1 $fixed $($ports[0]) $($ports[1])`""
}
function Wish($pc, $version) {
    $state = Send $pc @{op='status'}
    # As "My Hive" asks for it: everything the version offers, and each PC keeps its own features.
    $all = @{list=$version.list; features=$version.offered ?? $version.features; built=$version.built}
    if (!(Send $pc @{op='manage';command=@{op='update';revision=$state.hive.revision;password='';version=$all}}).ok) { throw 'The wish was refused' }
}
function Test-Same($a, $b) { $a.list -ceq $b.list -and $a.features -eq $b.features }
function Wait-UpdateCleanup {
    # The new service can answer before the previous installer releases its executable.
    for ($i = 0; $i -lt 60 -and (Test-Path "$base/ChubbyLight-update.exe"); $i++) { Start-Sleep -Milliseconds 250 }
    Assert (!(Test-Path "$base/ChubbyLight-update.exe") -and !(Get-ChildItem "$data/Update" -ErrorAction SilentlyContinue)) 'and no copy of it stays behind'
}

if ((Test-Path $base) -or (Test-Path $data) -or (Get-Service $name -ErrorAction SilentlyContinue)) { throw "Remove the leftover $name first" }
$liveTest = & "$PSScriptRoot/Reserve-StreamPorts.ps1"
try {
    $first, $second, $bad = $Installer, $Next, $Broken | ForEach-Object { Get-Version $_ '--verify',"$Selection",$_ }
    $ports = Get-TestDiscoveryPort 2
    $socket = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0); $socket.Start(); $fixed = $socket.LocalEndpoint.Port; $socket.Stop()
    & $Installer --install-system $Selection $name | Out-Host
    if ($LASTEXITCODE) { throw 'Installation failed' }
    Set-Loopback
    $null = New-Item -ItemType Directory $guest
    & $Creator prepare "$data/device" "$guest/invitation.bin" | Out-Host
    & "$program/ChubbyService.exe" activate "$data/device" "$guest/invitation.bin" | Out-Host
    # The other PC already has the next version. It is a copy without a service.
    & $Next --extract $Selection "$guest/app" | Out-Host
    & "$program/Runner.exe" --verify $Selection $Next | Out-Host
    if ($LASTEXITCODE) { throw 'The installed version does not know the publisher of the next one' }
    $runner = [IO.File]::OpenRead($Next)
    try {
        # The program and its signed list, as an installation keeps them.
        $tail = [byte[]]::new(44); $null = $runner.Seek(-44, 'End'); $runner.ReadExactly($tail)
        $size = 108 + [BitConverter]::ToUInt32($tail, 0)
        $list = [byte[]]::new($size); $null = $runner.Seek(-$size, 'End'); $runner.ReadExactly($list)
        $entry = [BitConverter]::ToUInt32($list, 24)
        $code = [byte[]]::new($entry); $null = $runner.Seek(0, 'Begin'); $runner.ReadExactly($code)
        [IO.File]::WriteAllBytes("$guest/app/Runner.exe", $code + $list)
    } finally { $runner.Dispose() }
    & "$guest/app/ChubbyService.exe" activate "$guest/device" "$guest/invitation.bin" | Out-Host
    $launcher = Start-Pc $program 'run',"$data/device"
    $id = (Send $launcher @{op='status'}).id
    if (!(Send $launcher @{op='setRule';id='';rule='pin';password=''}).ok) { throw 'Cannot set the rule' }
    $other = Start-Pc "$guest/app" 'run',"$guest/device",'127.0.0.1','0',$ports[1],$ports[0]
    $state = Wait-State $launcher { param($s) $s.computers.Count -and $s.computers[0].online -and $s.computers[0].version } 'The two PCs did not find each other'
    Assert ((Test-Same $state.version $first) -and (Test-Same $state.computers[0].version $second)) 'each PC knows its own version and that of the other one'
    $null = Wait-State $other { param($s) $s.computers.Count -and $s.computers[0].online } 'The other PC did not find this one'

    Assert ((Install $Next).reason -eq 'unwanted' -and (Test-Same (Get-Version "$program/Runner.exe" '--check-features') $first)) 'a program of the user cannot install a version that nobody in the Hive asked for'
    Wish $other $second
    $null = Wait-State $launcher { param($s) $s.hive.update.due } 'The wish did not arrive'
    Assert (!(Send $other @{op='status'}).hive.update.due) 'the wish arrives at the PC that needs it, and only there'
    $junk = "$guest/junk.exe"
    [IO.File]::WriteAllBytes($junk, [byte[]]::new(100000))
    $answers = foreach ($file in $Installer, $Broken, $Stranger, $junk, "$guest/none.exe") { (Install $file).reason }
    Assert (!($answers | Where-Object { $_ -ne 'invalid' }) -and (Send $launcher @{op='status'}).hive.update.due) "another version of ours, one from a stranger, junk and nothing are refused ($answers)"

    $follow = { param($version, $from) Get-Answer "$program/features/Hive updates.exe" (@{fetch=$version;from=@($from | ForEach-Object { @{id=$_;features=$Selection} })} | ConvertTo-Json -Compress -Depth 4) 100 | ConvertFrom-Json }
    # The program ends in the middle of the copy. The next one goes on there.
    function Get-Part { Get-ChildItem "$data/Update/in-*/*/*.chubbypart" -ErrorAction SilentlyContinue }
    $wish = @{fetch=$second;from=@(@{id=$state.computers[0].id;features=$Selection})} | ConvertTo-Json -Compress -Depth 4
    $least = 1MB
    $sizes = foreach ($round in 1,2) {
        $info = [Diagnostics.ProcessStartInfo]::new("$program/features/Hive updates.exe")
        $info.UseShellExecute = $false; $info.CreateNoWindow = $true; $info.RedirectStandardOutput = $true
        $info.ArgumentList.Add($wish)
        $copy = [Diagnostics.Process]::Start($info)
        for ($i = 0; $i -lt 6000 -and !$copy.HasExited -and !((Get-Part | Select-Object -First 1).Length -gt $least); $i++) { Start-Sleep -Milliseconds 5 }
        $copy.Kill(); $copy.WaitForExit()
        $parts = @(Get-Part)
        $parts.Count
        $parts[0].Length
        # Starting anew would make a second one, because its name says which file it belongs to.
        $least = $parts[0].Length + 1MB
    }
    Assert ($sizes[0] -eq 1 -and $sizes[2] -eq 1 -and $sizes[3] -gt $sizes[1]) "a copy that broke off goes on where it stopped ($([int]($sizes[1] / 1MB)) MB, then $([int]($sizes[3] / 1MB)) MB)"
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $answer = & $follow $second $state.computers[0].id
    Assert ($answer.done -and (Test-Same (Get-Version "$program/Runner.exe" '--check-features') $second)) "it fetches that version from the other PC and installs it ($([int]$watch.Elapsed.TotalSeconds) s)"
    Assert ($launcher.WaitForExit(5000)) 'what ran of the old version has ended'
    $launcher = Start-Pc $program 'run',"$data/device"
    $state = Send $launcher @{op='status'}
    Assert ($state.id -eq $id -and (Test-Same $state.version $second) -and !$state.hive.update.due -and $state.defaultRule -ceq 'pin') 'the new version runs with the same identity and rules, and nothing is left to do'
    Wait-UpdateCleanup

    # Back again. This PC still has that version, so it needs nobody.
    $previous = (Get-Answer "$program/features/Hive updates.exe" '--show' | ConvertFrom-Json).previous
    Assert (Test-Same $previous $first) 'it knows the version before'
    Wish $launcher $previous
    Assert (Send $launcher @{op='status'}).hive.update.due 'going back concerns this PC, too'
    $answer = & $follow $previous @()
    Assert ($answer.done -and (Test-Same (Get-Version "$program/Runner.exe" '--check-features') $first)) 'and works without the other PC'
    $launcher = Start-Pc $program 'run',"$data/device"
    $state = Send $launcher @{op='status'}
    Assert ($state.id -eq $id -and (Test-Same $state.version $first) -and !$state.hive.update.due -and $state.defaultRule -ceq 'pin') 'the restored service is running with the same identity and rules'
    Wait-UpdateCleanup

    # A version that doesn't start.
    Wish $launcher $bad
    $answer = Install $Broken
    if (!$answer.ok) { throw "The signed version was refused: $($answer.reason)" }
    for ($i = 0; $i -lt 40 -and !(Get-Process ChubbyLight-update -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 100 }
    for ($i = 0; $i -lt 400 -and (Get-Process ChubbyLight-update -ErrorAction SilentlyContinue); $i++) { Start-Sleep -Milliseconds 250 }
    $launcher = Start-Pc $program 'run',"$data/device"
    $state = Send $launcher @{op='status'}
    Assert ($state.id -eq $id -and (Test-Same $state.version $first)) 'if a version does not start, the one before comes back'
    Assert (!$state.hive.update.due) 'and nothing tries it again by itself'
    $launcher.StandardInput.Close()
    $null = $launcher.WaitForExit(20000)

    # The power fails while an update unpacks, or in the moment between the two versions.
    Invoke-Elevated 'cmd.exe' "/c net stop $name & mkdir `"$($base.Replace('/','\'))\next\half`""
    & $Next --install-system $Selection $name | Out-Host
    Assert (!$LASTEXITCODE -and (Test-Same (Get-Version "$program/Runner.exe" '--check-features') $second)) 'opening the file by hand also updates, whatever a broken update left behind'
    Invoke-TestChange Interrupt
    & $Broken --install-system $Selection $name | Out-Host
    Assert ($LASTEXITCODE -eq 3 -and (Test-Same (Get-Version "$program/Runner.exe" '--check-features') $second)) 'a failed repair restores the only working version'
    Invoke-TestChange InterruptChange
    & $Broken --install-system $Selection $name | Out-Host
    Assert ($LASTEXITCODE -eq 3 -and (Test-Same (Get-Version "$program/Runner.exe" '--check-features') $second)) 'also after a change of features that broke off'
    foreach ($moment in 'InterruptLate','InterruptUpgrade') {
        Invoke-TestChange $moment
        & $Broken --install-system $Selection $name | Out-Host
        $launcher = Start-Pc $program 'run',"$data/device"
        Assert ($LASTEXITCODE -eq 3 -and (Test-Same (Get-Version "$program/Runner.exe" '--check-features') $second) -and (Send $launcher @{op='status'}).id -eq $id) "the last version that worked outlives one that never did ($moment)"
        $launcher.StandardInput.Close(); $null = $launcher.WaitForExit(20000)
    }
    Invoke-TestChange Interrupt
    & $Installer --install-system $Selection $name | Out-Host
    if ($LASTEXITCODE) { throw 'The repair failed' }
    $launcher = Start-Pc $program 'run',"$data/device"
    Assert ((Send $launcher @{op='status'}).id -eq $id) 'and repairs a PC that lost its program, with the same identity'

    # Removed and installed again. The place in the Hive stays, but nobody gets in as before.
    $known = (Send $launcher @{op='status'}).computers[0].id
    foreach ($rule in @{id='';rule='instant'}, @{id=$known;rule='instant'}) { if (!(Send $launcher (@{op='setRule';password=''} + $rule)).ok) { throw 'Cannot set the rule' } }
    if ($Selection -band 1 -and !(Send $launcher @{op='allowFeature';feature='AI agents';id=$known;enabled=$true}).ok) { throw 'Cannot allow agents' }
    $launcher.StandardInput.Close(); $null = $launcher.WaitForExit(20000)
    Invoke-Elevated "$program/Runner.exe" "--remove-system $Selection $name"
    # Twice before anyone opens it.
    foreach ($time in 1,2) {
        & $Installer --install-system $Selection $name | Out-Host
        if ($LASTEXITCODE) { throw 'The second installation failed' }
    }
    $launcher = Start-Pc $program 'run',"$data/device"
    $state = Send $launcher @{op='status'}
    Assert ($state.id -eq $id -and $state.defaultRule -ceq 'ask' -and $state.computers[0].rule -ceq 'default' -and !@($state.channels.permissions.'AI agents'.peers).Count) 'a PC that was removed and comes back asks everyone again'
} finally {
    foreach ($process in $children) { if (!$process.HasExited) { try { $process.StandardInput.Close() } catch { }; if (!$process.WaitForExit(12000)) { $process.Kill() } } }
    if (Test-Path "$program/Runner.exe") { Invoke-Elevated "$program/Runner.exe" "--remove-system $Selection $name" }
    Invoke-TestChange Cleanup
    Remove-Item -Recurse -Force $data, $guest -ErrorAction SilentlyContinue
    $liveTest.Dispose()
}
