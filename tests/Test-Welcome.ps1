# PowerShell 7. A PC of a test Hive adds another one: it offers a file for download, the new one knocks, and it hands over the invitation after a yes. Everything
# stays on loopback. The code for a phone is in tests/core/device.cpp and Test-Phone.ps1.
param([Parameter(Mandatory)][string]$Service, [Parameter(Mandatory)][string]$Creator)
$ErrorActionPreference = 'Stop'
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-welcome-')
$children = [Collections.Generic.List[Diagnostics.Process]]::new()
function Start-Service {
    $info = [Diagnostics.ProcessStartInfo]::new((Resolve-Path -LiteralPath $Service).Path)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $info.RedirectStandardInput = $info.RedirectStandardOutput = $info.RedirectStandardError = $true
    foreach ($value in $args) { $info.ArgumentList.Add("$value") }
    $process = [Diagnostics.Process]::Start($info)
    $children.Add($process)
    $process
}
function Read-Answer($process) { $process.StandardOutput.ReadLineAsync().WaitAsync([TimeSpan]::FromSeconds(10)).GetAwaiter().GetResult() }
function Send($process, $command) {
    $process.StandardInput.WriteLine(($command | ConvertTo-Json -Compress -Depth 4))
    Read-Answer $process | ConvertFrom-Json
}
function Open-Welcome { (Send $pc @{op='welcome'; phone=$false; command=@{op='copy'; password=''; revision=(Send $pc @{op='status'}).hive.revision}}).welcome }
function Get-State { (Send $pc @{op='status'}).welcomed }
# Knocks, and hears 10 for yes, 11 for no, 12 if nobody waits for it, 13 if that PC isn't there.
function Start-Knock($file, $place = 'new pc') { Start-Service fetch $file "$folder/$place" 127.0.0.1 $search }
function Wait-Knock($process) { if (!$process.WaitForExit(30000)) { throw 'No answer to the knock' }; $process.ExitCode }
function Get-Guest { for ($i = 0; $i -lt 40 -and !($guests = @((Send $pc @{op='status'}).knocking)); $i++) { Start-Sleep -Milliseconds 200 }; $guests }
function Assert($condition, $message) { if (!$condition) { throw "Failed: $message" }; "PASS $message" }
try {
    $liveTest = & "$PSScriptRoot/Reserve-StreamPorts.ps1"
    & $Creator prepare "$folder/pc" "$folder/invitation" | Out-Null
    & $Service activate "$folder/pc" "$folder/invitation" | Out-Null
    if ($LASTEXITCODE) { throw 'Cannot create the test Hive' }
    $probe = [Net.Sockets.UdpClient]::new([Net.IPEndPoint]::new([Net.IPAddress]::Loopback, 0))
    $search = $probe.Client.LocalEndPoint.Port
    $probe.Dispose()
    $pc = Start-Service run "$folder/pc" 127.0.0.1 0 $search 0
    $rules = @{op='configure'; management='restricted'; admins=@((Send $pc @{op='status'}).id); managementPassword=''; join='ask'; joinPassword=''; password=''; revision=(Send $pc @{op='status'}).hive.revision}
    if (!(Send $pc @{op='manage'; command=$rules}).ok) { throw 'Cannot set the rules of the Hive' }

    # The download. The file stands for ChubbyLight.exe.
    $bytes = [byte[]]::new(5MB + 7)
    [Random]::new(1).NextBytes($bytes)
    [IO.File]::WriteAllBytes("$folder/program", $bytes)
    $offer = Start-Service offer "$folder/program" 127.0.0.1 0
    $web = "http://127.0.0.1:$(Read-Answer $offer)"
    $page = Invoke-WebRequest $web
    Assert ($page.Content.Contains('ChubbyLight.exe') -and $page.Headers.'Content-Type' -like 'text/html*') 'a browser gets a page that starts the download'
    Invoke-WebRequest "$web/ChubbyLight.exe" -OutFile "$folder/loaded"
    Assert ((Get-FileHash "$folder/loaded").Hash -eq (Get-FileHash "$folder/program").Hash) 'the file arrives complete'
    $others = '/invitation', '/../invitation', '/ChubbyLight.exe/../pc/profile.bin' | ForEach-Object { (Invoke-WebRequest "$web$_" -SkipHttpErrorCheck).StatusCode }
    Assert (!($others -ne 404)) 'nothing else can be fetched'
    # Setup of the new PC takes only what it needs of the features beside it.
    Assert ((Invoke-WebRequest "$web/features.exe" -SkipHttpErrorCheck).StatusCode -eq 404) 'without features beside it the page says so'
    [IO.File]::WriteAllBytes("$folder/features.exe", $bytes)
    function Get-Range($range) { $answer = Invoke-WebRequest "$web/features.exe" -Headers @{Range=$range} -SkipHttpErrorCheck -SkipHeaderValidation; [pscustomobject]@{code=[int]$answer.StatusCode; range="$($answer.Headers.'Content-Range')"; bytes=$answer.RawContentStream.ToArray()} }
    $end = Get-Range 'bytes=-1000'
    $middle = Get-Range 'bytes=70000-140001'
    Assert ($end.code -eq 206 -and $end.range -eq "bytes $($bytes.Length - 1000)-$($bytes.Length - 1)/$($bytes.Length)" -and !(Compare-Object $end.bytes $bytes[-1000..-1]) -and
            $middle.code -eq 206 -and $middle.bytes.Length -eq 70002 -and $middle.bytes[0] -eq $bytes[70000] -and $middle.bytes[-1] -eq $bytes[140001]) 'it gives any part of the features'
    Assert ((Get-Range "bytes=$($bytes.Length)-").code -eq 416 -and (Get-Range 'bytes=9-3').code -eq 416 -and (Get-Range 'bytes=x').code -eq 416) 'and refuses parts that make no sense'
    $silent = [Net.Sockets.TcpClient]::new('127.0.0.1', ([uri]$web).Port)
    Assert ((Invoke-WebRequest $web).StatusCode -eq 200) 'someone who says nothing keeps nobody out'
    $offer.StandardInput.Close()
    if (!$offer.WaitForExit(5000)) { throw 'The download page stays' }
    $silent.Dispose()
    Assert (!(Test-Connection 127.0.0.1 -TcpPort ([uri]$web).Port -TimeoutSeconds 2)) 'afterwards the page is gone'

    # The knock.
    $welcome = Open-Welcome
    [IO.File]::WriteAllText("$folder/new", $welcome.file)
    Assert (!$welcome.code -and !$welcome.file.Contains((Get-Content "$folder/invitation" -Raw | ConvertFrom-Json).body.token)) 'the downloaded file has no invitation in it'
    $null = Send $pc @{op='welcome'}
    Assert ((Wait-Knock (Start-Knock "$folder/new")) -eq 12) 'nobody can come in before someone asks for it'
    $welcome = Open-Welcome
    if (!(Send $pc @{op='welcome';page=8080}).ok) { throw 'Cannot say where the page is' }
    # The root names a folder on the new PC, so it can't be just anything.
    [IO.File]::WriteAllText("$folder/evil", $welcome.file.Replace(($welcome.file | ConvertFrom-Json).root, '..\..\evil'))
    Assert ((Wait-Knock (Start-Knock "$folder/evil")) -eq 1) 'a parcel that names a folder is refused'
    [IO.File]::WriteAllText("$folder/stranger", $welcome.file.Replace($welcome.id, 'A' * 64))
    Assert ((Wait-Knock (Start-Knock "$folder/stranger")) -eq 13) 'only the PC the file came from is asked'
    Assert (!(Send $pc @{op='welcome'; guest=('B' * 64); yes=$true}).ok) 'nobody is let in who never knocked'
    $knock = Start-Knock "$folder/new"
    $guest = @(Get-Guest)
    Assert ($guest.Count -eq 1 -and $guest[0].name -eq $env:COMPUTERNAME -and !$knock.HasExited -and (Get-State) -eq 'open') 'the new PC knocks with its name and waits'
    $null = Send $pc @{op='welcome'; guest=$guest[0].id; yes=$false}
    Assert ((Wait-Knock $knock) -eq 11 -and (Get-Content "$folder/new" -Raw) -eq $welcome.file) 'after a no it gets nothing'
    $knock = Start-Knock "$folder/new"
    $guest = @(Get-Guest)
    $null = Send $pc @{op='welcome'; guest=$guest[0].id; yes=$true}
    Assert ((Wait-Knock $knock) -eq 10 -and (Get-State) -eq 'used' -and (Read-Answer $knock) -eq 'http://127.0.0.1:8080/') 'after a yes it gets the invitation, and hears where the features are'
    [IO.File]::WriteAllText("$folder/second", $welcome.file)
    Assert ((Wait-Knock (Start-Knock "$folder/second")) -eq 12) 'it works once'

    # What came through the network is as good as the private file.
    # The Hive asks about everyone who joins, but someone has just said yes to this key.
    $joining = "$folder/new pc/joining-$(($welcome.file | ConvertFrom-Json).root)"
    $guest = Start-Service enroll $joining "$folder/new" 127.0.0.1 0 0 $search
    for ($i = 0; $i -lt 60 -and !($in = (Send $guest @{op='status'}).active); $i++) { Start-Sleep -Milliseconds 250 }
    $state = Send $pc @{op='status'}
    Assert ($in -and @($state.computers).Count -eq 1 -and !@($state.incoming).Count) 'the new PC joins with it, and nobody is asked twice'
    # Someone else with the same file still has to be let in.
    $other = Start-Service enroll "$folder/other" "$folder/new" 127.0.0.1 0 0 $search
    for ($i = 0; $i -lt 60 -and !($asked = @((Send $pc @{op='status'}).incoming)); $i++) { Start-Sleep -Milliseconds 250 }
    Assert ($asked.Count -eq 1 -and $asked[0].joining -and !(Send $other @{op='status'}).active) 'the yes was for that PC alone'
    $other.StandardInput.Close()
    $null = $other.WaitForExit(8000)

    $null = Open-Welcome
    $knock = Start-Knock "$folder/second" 'later'
    $guest = @(Get-Guest)
    $knock.Kill()
    for ($i = 0; $i -lt 60 -and @((Send $pc @{op='status'}).knocking).Count; $i++) { Start-Sleep -Milliseconds 200 }
    Assert ($guest.Count -eq 1 -and !@((Send $pc @{op='status'}).knocking).Count) 'who goes away again is not shown any more'
    $knock = Start-Knock "$folder/second" 'later'
    $null = Get-Guest
    $null = Send $pc @{op='welcome'}
    Assert ((Wait-Knock $knock) -eq 12 -and (Get-State) -eq '') 'closing the page ends it for whoever still waits'
} finally {
    foreach ($process in $children) { if (!$process.HasExited) { $process.StandardInput.Close(); if (!$process.WaitForExit(8000)) { $process.Kill() } } }
    Remove-Item -LiteralPath $folder -Recurse -Force
    if ($liveTest) { $liveTest.Dispose() }
}
