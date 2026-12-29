# PowerShell 7. A phone joins a Hive of its own on this PC, meets it and is removed again. -Device is a virtual phone, which reaches this PC as 10.0.2.2.
param(
    [Parameter(Mandatory)][string]$Service,
    [Parameter(Mandatory)][string]$Creator,
    [Parameter(Mandatory)][string]$App,
    [Parameter(Mandatory)][string]$Adb,
    [Parameter(Mandatory)][ValidatePattern('^emulator-\d+$')][string]$Device,
    [switch]$Conflict, # Two offline edits of the test Hive, then a decision on the PC.
    [switch]$Stream  # Needs the service of an installed ChubbyLight with "Microphone" and "Messenger", and a desktop.
)
$ErrorActionPreference = 'Stop'
if ($Stream -and $Conflict) { throw 'Run the stream and conflict tests separately' }
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-phone-')
$name = 'chubby.hive.test'
$pc = $phone = $null
# The user's own messages and desktop stay out of it.
$env:CHUBBY_MESSAGES = "$folder/messages"
$env:CHUBBY_DESKTOP = "$folder/desktop"
function Send($command) {
    $pc.StandardInput.WriteLine(($command | ConvertTo-Json -Compress -Depth 4))
    $pc.StandardOutput.ReadLineAsync().WaitAsync([TimeSpan]::FromSeconds(8)).GetAwaiter().GetResult() | ConvertFrom-Json
}
function Start-Quietly($program, $arguments, [switch]$Listens) {
    $info = [Diagnostics.ProcessStartInfo]::new($program)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $info.RedirectStandardOutput = $true
    $info.StandardOutputEncoding = [Text.Encoding]::UTF8
    $info.RedirectStandardInput = $Listens
    foreach ($value in $arguments) { $info.ArgumentList.Add("$value") }
    [Diagnostics.Process]::Start($info)
}
try {
    $liveTest = & "$PSScriptRoot/Reserve-StreamPorts.ps1"
    & $Creator prepare "$folder/pc" "$folder/invitation" | Out-Null
    & $Service activate "$folder/pc" "$folder/invitation" | Out-Null
    if ($LASTEXITCODE) { throw 'Cannot create the test Hive' }
    $probe = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0)
    $probe.Start(); $port = $probe.LocalEndpoint.Port; $probe.Stop()
    $pc = Start-Quietly $Service @('run', "$folder/pc", '127.0.0.1', $port, 0, 0) -Listens
    function Edit-Hive($command) { Send @{op='manage'; command=($command + @{password=''; revision=(Send @{op='status'}).hive.revision})} }
    if (!(Edit-Hive @{op='configure'; management='open'; admins=@(); managementPassword=$null; join='password'; joinPassword='secret'}).ok) { throw 'Cannot set the password' }
    $welcome = (Send @{op='welcome'; phone=$true; command=@{op='copy'; password=''; revision=(Send @{op='status'}).hive.revision}}).welcome
    $code = "CHUBBYLIGHT:$($welcome.id):$($welcome.code):${port}:10.0.2.15:10.0.2.2"

    & $Adb -s $Device install -r -t -g $App | Out-Null
    if ($LASTEXITCODE) { throw 'Cannot install the test on the virtual phone' }
    $code = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes($code)).Replace('+', '-').Replace('/', '_')
    $extra = @(if ($Stream) { '-e','stream','1' } elseif ($Conflict) { '-e','conflict','1' })
    $phone = Start-Quietly $Adb (@('-s', $Device, 'shell', 'am', 'instrument', '-w', '-e', 'code', $code) + $extra + "$name/chubby.hive.Join")
    $report = $phone.StandardOutput.ReadToEndAsync()
    $until = [datetime]::UtcNow.AddSeconds(40)
    while (!($member = @((Send @{op='status'}).computers | Where-Object phone)[0]) -and !$phone.HasExited -and [datetime]::UtcNow -lt $until) { Start-Sleep -Milliseconds 100 }
    if ($member) {
        if ($member.name -ne 'Test 📱' -or $member.online -or $member.rule -ne 'default') { throw 'The PC takes the phone for something else' }
        'PASS the PC sees a phone and its name'
        if ($Stream) {
            $said = $null
            for ($i = 0; $i -lt 150 -and !$said -and !$phone.HasExited; ++$i) { Start-Sleep -Milliseconds 200; $all = Get-Content "$folder/messages/messages.json" -Raw -ErrorAction Ignore | ConvertFrom-Json; $said = $all ? @($all.($member.id))[0] : $null }
            if ($said.text -ne 'Hi from the phone 📱' -or $said.mine) {
                if ($phone.HasExited) { $report.Result }
                throw 'The message of the phone did not arrive'
            }
            'PASS the PC has a message of the phone'
            for ($i = 0; $i -lt 50 -and !(Test-Path "$folder/desktop/film.mp4"); ++$i) { Start-Sleep -Milliseconds 200 }
            $film = [IO.File]::ReadAllBytes("$folder/desktop/film.mp4")
            if ((Get-Content "$folder/desktop/note.txt" -Raw) -cne 'Grüße' -or $film.Length -ne 5000000 -or $film[4999999] -ne 4999999 % 251 -or $film[2000000] -ne 2000000 % 251) { throw 'The files of the phone did not arrive' }
            'PASS and its files on the desktop'
            $inbox = Get-Content "$folder/messages/messages.json" -Raw | ConvertFrom-Json
            $photos = @($inbox.($member.id) | Where-Object { $_.file -like '*.png' })
            if ($photos.Count -ne 2 -or !$photos[0].batch -or $photos[0].batch -ne $photos[1].batch) { throw 'Photo batch lost' }
            if ($photos[0].ratio -ne 0.5 -or $photos[1].ratio -ne 3) { throw "Wrong aspect ratios $($photos.ratio)" }
            'PASS the PC keeps the album together and measures both aspect ratios'
            $bytes = [byte[]]::new(3000000)
            for ($i = 0; $i -lt $bytes.Length; ++$i) { $bytes[$i] = $i % 253 }
            [IO.File]::WriteAllBytes("$folder/back.bin", $bytes)
            foreach ($wish in @{text='And back 🐤'}, @{files=@("$folder/desktop/tall.png","$folder/desktop/wide.png")}, @{files=@("$folder/back.bin")}) {
                & "$(Split-Path $Service)/features/Messenger.exe" ((@{to=$member.id} + $wish) | ConvertTo-Json -Compress) | Out-Null
            }
        }
        if ($Conflict) {
            # Keep the original admission. The phone carries the first change back to the second branch.
            $null = New-Item -ItemType Directory "$folder/other"
            Copy-Item "$folder/pc/profile.bin" "$folder/other/profile.bin"
            $policy = @{op='configure'; management='open'; admins=@(); managementPassword=$null; joinPassword=$null}
            if (!(Edit-Hive ($policy + @{join='ask'})).ok) { throw 'Cannot set the first rule' }
            Start-Sleep -Seconds 4
            $pc.StandardInput.Close()
            if (!$pc.WaitForExit(10000)) { throw 'First branch did not stop' }
            $pc = Start-Quietly $Service @('run', "$folder/other", '127.0.0.1', $port, 0, 0) -Listens
            if (!(Edit-Hive ($policy + @{join='pin'})).ok) { throw 'Cannot set the second rule' }
            $until = [datetime]::UtcNow.AddSeconds(15)
            while (!($info = (Send @{op='status'}).hive).conflict) {
                if ($phone.HasExited -or [datetime]::UtcNow -gt $until) { throw 'No competing rules arrived' }
                Start-Sleep -Milliseconds 100
            }
            if ($info.choices.Count -ne 2) { throw 'Expected both rules' }
            foreach ($choice in $info.choices) {
                if (!(Edit-Hive @{op='endorse'; branch=$choice.id; target=$info.choices[0].id}).ok) { throw 'Cannot resolve the rules' }
            }
            'PASS the PC received both rules through the phone and resolved the conflict'
        }
        # The phone keeps asking until it hears a no.
        Start-Sleep -Seconds ($Stream ? 15 : 3)
        if (!(Edit-Hive @{op='remove'; id=$member.id}).ok) { throw 'Cannot remove the phone' }
    }
    if (!$phone.WaitForExit(40000)) {
        $phone.Kill()
        throw "The phone does not finish. It got this far:`n$($report.Result)"
    }
    $report.Result.Split("`n") | Where-Object { $_.Trim() } | ForEach-Object { $_.TrimEnd() }
    if ($report.Result -notmatch '(?m)^DONE') { throw 'The phone failed' }
} finally {
    if ($phone -and !$phone.HasExited) { $phone.Kill() }
    if ($liveTest) { & $Adb -s $Device uninstall $name | Out-Null }
    if ($pc) { $pc.StandardInput.Close(); if (!$pc.WaitForExit(10000)) { $pc.Kill() } }
    Remove-Item Env:CHUBBY_MESSAGES, Env:CHUBBY_DESKTOP
    Remove-Item -LiteralPath $folder -Recurse -Force
    if ($liveTest) { $liveTest.Dispose() }
}
