# PowerShell 7. The feature "AI agents" between two PCs of one Hive on loopback, spoken to the way Claude Code does it.
param(
    [Parameter(Mandatory)][string]$Service,  # ChubbyService.exe
    [Parameter(Mandatory)][string]$Creator,  # PrepareHive.exe
    [Parameter(Mandatory)][string]$Feature   # AI agents.exe
)
$ErrorActionPreference = 'Stop'
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-agents-').FullName
$children = [Collections.Generic.List[Diagnostics.Process]]::new()
$null = New-Item -ItemType Directory "$folder/app/features"
$exe = (Copy-Item -LiteralPath $Service -Destination "$folder/app" -PassThru).FullName
$agents = (Copy-Item -LiteralPath $Feature -Destination "$folder/app/features/AI agents.exe" -PassThru).FullName
# Stands in for the signed list of an installation.
[IO.File]::WriteAllText("$folder/runner.cs", 'class Runner { static void Main() { System.Console.WriteLine("+features/AI agents.exe"); } }')
& "$env:WINDIR/Microsoft.NET/Framework64/v4.0.30319/csc.exe" /nologo "/out:$folder\app\Runner.exe" "$folder\runner.cs"

. "$PSScriptRoot/../TestPc.ps1" -ReplySeconds 60
$script:number = 0
function Ask($method, $params) {
    $script:number++
    $answer = Send $agent @{jsonrpc='2.0';id=$script:number;method=$method;params=$params}
    if ($answer.id -ne $script:number) { throw "Wrong answer to $method" }
    $answer.result
}
function Use($tool, $values) {
    $result = Ask 'tools/call' @{name=$tool;arguments=$values}
    $script:failed = [bool]$result.isError
    $script:picture = ($result.content | Where-Object type -eq image).data
    ($result.content | Where-Object type -eq text).text -join "`n"
}
function Assert($condition, $message) { if (!$condition) { throw "Failed: $message. The last answer was: $text" }; "PASS $message" }
function Get-Work { (Send $sharing @{op='status'}).channels }
function Hash($path) { Get-ChildItem -LiteralPath $path -Recurse -File | Sort-Object FullName | ForEach-Object { [IO.Path]::GetRelativePath($path, $_.FullName) + (Get-FileHash -LiteralPath $_.FullName).Hash + $_.LastWriteTimeUtc.Ticks } }

try {
    & $Creator prepare "$folder/one/device" "$folder/invitation" | Out-Null
    if ($LASTEXITCODE) { throw 'Cannot create the test Hive' }
    foreach ($name in 'one','two') {
        # The pipeline makes PowerShell wait for this GUI executable.
        & $exe activate "$folder/$name/device" "$folder/invitation" | Out-Null
        if ($LASTEXITCODE) { throw "Cannot activate $name" }
    }
    $port = Get-TestDiscoveryPort
    $sharing = Start-TestProgram $exe 'run',"$folder/one/device",'127.0.0.1','0',"$port",'0'
    $name = (Send $sharing @{op='status'}).name
    $guest = Start-TestProgram $exe 'run',"$folder/two/device",'127.0.0.1','0','0',"$port"
    $there = (Wait-State $guest { param($s) $s.computers.online -contains $true } 'The two PCs did not find each other' 20).id

    $agent = Start-TestProgram $agents '--installation','two'
    $hello = Ask 'initialize' @{protocolVersion='2025-06-18';capabilities=@{};clientInfo=@{name='test-agent';title='Test agent'}}
    $agent.StandardInput.WriteLine('{"jsonrpc":"2.0","method":"notifications/initialized"}')
    $duck = $hello.serverInfo.icons[0]
    Assert ($duck.mimeType -eq 'image/png' -and $duck.src.StartsWith('data:image/png;base64,iVBORw0KGgo') -and $duck.sizes[0] -eq '32x32') 'the agent advertises its duck offline'
    Assert ($hello.serverInfo.name -eq 'chubbylight' -and (Ask 'tools/list' @{}).tools.Count -eq 11) 'an agent connects and finds its tools'
    Assert ((Use computers @{}) -match "doesn't let AI agents" -and !(Get-Work).working) 'without permission the other PC refuses, and says who can change that'
    $null = Use run @{pc=$name;command='hostname'}
    Assert $script:failed 'a command is refused too'

    $permit = { param($enabled) $answer = Send $sharing @{op='allowFeature';feature='AI agents';id=$there;enabled=$enabled}; if (!$answer.ok) { throw 'Permission not saved' } }
    & $permit $true
    Assert ((Use computers @{}) -match 'ready\. ') 'with permission it is ready at once'
    $text = Use run @{pc=$name;command="'Grüße 你好 🎉'`n[Console]::Error.WriteLine('trouble')`ncmd /c exit 7"}
    Assert ($text -match 'Grüße 你好 🎉' -and $text -match 'trouble' -and $text -match 'Ended with code 7') 'output, errors, exit code and every alphabet arrive'
    $text = Use run @{pc=$name;shell='cmd';folder=$env:WINDIR;command='cd & echo "a b" äöü'}
    Assert ($text -match [regex]::Escape($env:WINDIR) -and $text -match '"a b" äöü' -and $text -match 'code 0') 'cmd works in a chosen folder'

    $null = Use run @{pc=$name;shell='cmd';command="echo 1`necho 2"}
    Assert $script:failed 'cmd refuses several lines, as it would only run the first'
    $text = Use run @{pc=$name;command="cmd /c exit 0; Get-Item C:\missing"}
    Assert ($text -match 'Ended with code 1') 'a failed end is a failure'
    $text = Use run @{pc=$name;command="'plain' | & `$env:WINDIR\System32\findstr.exe /b plain; if ('?'.Length -ne 1) { 'broken' }"}
    Assert ($text -match '(?m)^plain' -and $text -match 'code 0') 'a program gets text without anything in front of it'
    $long = Use run @{pc=$name;command="'" + ('ü' * 20000) + "'.Length"}
    Assert ($long -match '20000' -and (Get-Work).working) 'a very long command works'
    $null = Use run @{pc=$name;command="'" + ('x' * 90000) + "'.Length"}
    Assert ($script:failed -and (Get-Work).working) 'one that is too long is refused, and nothing else ends'

    $watch = [Diagnostics.Stopwatch]::StartNew()
    $text = Use run @{pc=$name;wait=1;command='1..3 | ForEach-Object { "step $_"; Start-Sleep 1 }; "finished"'}
    $id = [int]([regex]::Match($text, 'Task (\d+) is still running').Groups[1].Value)
    Assert ($id -and $text -match 'step 1' -and (Use task @{pc=$name}) -match "Task $id, running") 'a long command becomes a task'
    $text = Use task @{pc=$name;id=$id}
    Assert ($text -match 'step 3' -and $text -notmatch 'step 1' -and $text -match 'finished' -and $text -match 'code 0') 'the agent comes back for the rest'
    $text = Use run @{pc=$name;wait=1;command='$name = [Console]::In.ReadLine(); "Hello $name"; Start-Sleep 60'}
    $id = [int]([regex]::Match($text, 'Task (\d+)').Groups[1].Value)
    Assert ((Use task @{pc=$name;id=$id;input="Anna`n"}) -match 'Hello Anna' -and (Get-Work).entries[-1].text -match 'wrote 5 characters to its task \d+$') 'a task gets input, and its length is written down, because it can be a password'
    Assert ((Use task @{pc=$name;id=$id;stop=$true}) -match 'Ended with code 1') 'an agent stops its task'
    $text = Use run @{pc=$name;wait=1;command='$all = [Console]::In.ReadToEnd(); "Got $($all.Length)"'}
    $id = [int]([regex]::Match($text, 'Task (\d+)').Groups[1].Value)
    Assert ((Use task @{pc=$name;id=$id;input='12345';end_input=$true;wait=10}) -match 'Got 5[\s\S]*code 0') 'and hears when its input ends'
    $text = Use run @{pc=$name;command='"x" * 100000'}
    $id = [int]([regex]::Match($text, 'id (\d+)').Groups[1].Value)
    $length = 0; while ($text -match 'more characters') { $length += ($text -replace '[^x]').Length; $text = Use task @{pc=$name;id=$id} }
    Assert ($length + ($text -split '\[')[0].Trim().Length -ge 100000) 'long output arrives in parts'

    $file = "$folder/remote/deep/notes.txt"
    $null = Use write_file @{pc=$name;path=$file;text="one`r`ntwo`r`nthree`r`n"}
    $null = Use write_file @{pc=$name;path=$file;text="four`r`n";append=$true}
    $null = Use edit_file @{pc=$name;path=$file;old="two`nthree";new="2`n3"}
    Assert ([IO.File]::ReadAllText($file) -ceq "one`r`n2`r`n3`r`nfour`r`n") 'files are written, continued and changed, with their line ends'
    Assert ((Use read_file @{pc=$name;path=$file;line=2;lines=2}) -replace '\r' -match "^2\n3\n\n\[Lines 2 to 3 of 4\]") 'a part of a file is read'
    $null = Use edit_file @{pc=$name;path=$file;old='missing';new='x'}
    Assert $script:failed 'a change that does not fit is refused'

    [IO.File]::WriteAllText("$folder/sixteen.txt", "Grüße`r`nEnde`r`n", [Text.Encoding]::Unicode)
    $null = Use edit_file @{pc=$name;path="$folder/sixteen.txt";old='Grüße';new='Hallo 你'}
    $null = Use write_file @{pc=$name;path="$folder/sixteen.txt";text='mehr';append=$true}
    Assert ([Text.Encoding]::Unicode.GetString([IO.File]::ReadAllBytes("$folder/sixteen.txt")) -ceq "`u{FEFF}Hallo 你`r`nEnde`r`nmehr") 'a file keeps its alphabet'

    $source = "$folder/Quelle äöü"
    $deep = "$source/" + (('a very long folder name to pass the old limit of Windows/' * 5).TrimEnd('/'))
    $null = New-Item -ItemType Directory $deep, "$source/empty"
    [IO.File]::WriteAllText("$deep/leaf.txt", 'leaf'); [IO.File]::WriteAllBytes("$source/nothing.bin", @())
    $bytes = [byte[]]::new(150MB); [Random]::new(1).NextBytes($bytes); [IO.File]::WriteAllBytes("$source/large.bin", $bytes)
    1..300 | ForEach-Object { [IO.File]::WriteAllText("$source/small $_.txt", "$_") }
    $null = New-Item -ItemType Junction "$source/circle" -Target $source
    $text = Use send_files @{pc=$name;from="$source\";to_folder="$folder/there"}
    Remove-Item -LiteralPath "$source/circle"
    Assert ($text -match 'Copied 303 files' -and $text -match 'circle: A link' -and !(Compare-Object (Hash $source) (Hash "$folder/there/Quelle äöü")) -and
            (Test-Path "$folder/there/Quelle äöü/empty")) 'a folder arrives complete, with long paths and dates, and without circles'
    $text = Use fetch_files @{pc=$name;from="$folder/there/Quelle äöü";to_folder="$folder/back"}
    Assert (!(Compare-Object (Hash $source) (Hash "$folder/back/Quelle äöü"))) 'and comes back the same'

    # Something is in the way: a folder has the name of a large file, a file that of a folder.
    $null = New-Item -ItemType Directory "$folder/blocked/Quelle äöü/large.bin/x"
    [IO.File]::WriteAllText("$folder/blocked/Quelle äöü/empty", 'a file')
    $text = Use send_files @{pc=$name;from=$source;to_folder="$folder/blocked"}
    Assert ($text -match 'Copied 302 files' -and $text -match 'large.bin: ' -and $text -match 'empty: A file has this name') 'what cannot be copied is named, and the rest arrives'
    $text = Use send_files @{pc=$name;from=$source;to_folder="$folder/there/huge.bin?"}
    Assert ($script:failed -and $text -notmatch 'key|json') "a folder that cannot exist gives a reason ($text)"

    # Cut the connection in the middle of a large file.
    $bytes = [byte[]]::new(500MB); [Random]::new(2).NextBytes($bytes); [IO.File]::WriteAllBytes("$folder/huge.bin", $bytes); $bytes = $null
    $agent.StandardInput.WriteLine((@{jsonrpc='2.0';id=999;method='tools/call';params=@{name='send_files';arguments=@{pc=$name;from="$folder/huge.bin";to_folder="$folder/there"}}} | ConvertTo-Json -Compress -Depth 9))
    for ($i = 0; $i -lt 2000 -and !($part = Get-ChildItem "$folder/there/*.chubbypart" | Where-Object { (Get-Item $_).Length -gt 50MB }); $i++) { Start-Sleep -Milliseconds 5 }
    $agent.Kill(); $agent.WaitForExit()
    Start-Sleep -Milliseconds 500
    $kept = (Get-Item "$folder/there/*.chubbypart").Length
    Assert ($kept -gt 50MB -and $kept -lt 500MB -and !(Test-Path "$folder/there/huge.bin")) "an interrupted copy has no name yet ($([int]($kept / 1MB)) of 500 MB)"
    $agent = Start-TestProgram $agents '--installation','two'
    $null = Ask 'initialize' @{protocolVersion='2025-06-18';capabilities=@{};clientInfo=@{name='test-agent'}}
    $null = Use send_files @{pc=$name;from="$folder/huge.bin";to_folder="$folder/there"}
    Assert ((Get-FileHash "$folder/huge.bin").Hash -eq (Get-FileHash "$folder/there/huge.bin").Hash -and !(Test-Path "$folder/there/*.chubbypart")) 'the next one continues, and the file is complete'

    [IO.File]::WriteAllText("$folder/mark.vbs", "CreateObject(""Scripting.FileSystemObject"").CreateTextFile(WScript.Arguments(0)).Close : WScript.Sleep 20000")
    $null = Use open @{pc=$name;path="$folder/mark.vbs";arguments="""$folder/opened.txt"""}
    for ($i = 0; $i -lt 50 -and !(Test-Path "$folder/opened.txt"); $i++) { Start-Sleep -Milliseconds 100 }
    Assert (Test-Path "$folder/opened.txt") 'a program opens as if the user had opened it'
    $opened = Get-CimInstance Win32_Process -Filter "Name='wscript.exe'" | Where-Object CommandLine -like "*$([IO.Path]::GetFileName($folder))*"
    $text = Use look @{pc=$name}
    $image = [Convert]::FromBase64String($script:picture)
    Assert ($image[0] -eq 0xFF -and $image[1] -eq 0xD8 -and $image.Length -gt 5000 -and $text -match 'The picture is \d+ x \d+') "the screen arrives as a picture ($([int]($image.Length / 1KB)) KB)"
    $text = Use control @{pc=$name;actions=@(@{wait=10})}
    Assert (!$script:failed -and $script:picture) 'after an action comes a new picture'

    $log = (Get-Work).entries
    Assert (($log | Where-Object { $_.text -match '^Test agent ran: ' -and $_.name -and $_.time }) -and ($log | Where-Object text -match 'looked at the screen')) 'the other PC shows what the agent did'

    # The permission goes away while something runs.
    $sleeper = { $text = Use run @{pc=$name;wait=2;command='$PID; Start-Sleep 300'}; $script:sleeping = [int]([regex]::Match($text, '(?m)^(\d+)\s*$').Groups[1].Value); if (!$script:sleeping) { throw "Not running: $text" } }
    . $sleeper
    Assert ((Get-Work).working[0].tasks -match 'Start-Sleep 300') 'the other PC shows what is running'
    & $permit $false
    Assert (!(Get-Process -Id $script:sleeping -ErrorAction Ignore) -and !(Get-Work).working) 'taking the permission away ends the running command'
    Assert ((Use run @{pc=$name;command='1'}) -match "doesn't let AI agents") 'and the next one is refused'
    & $permit $true
    . $sleeper
    $null = Send $sharing @{op='pause';enabled=$true}
    Start-Sleep 2
    Assert (Get-Process -Id $script:sleeping -ErrorAction Ignore) 'pausing hosting leaves agents running'
    $watch.Restart()
    $null = Send $sharing @{op='stopFeature';feature='AI agents';enabled=$true}
    Assert (!(Get-Process -Id $script:sleeping -ErrorAction Ignore) -and $watch.ElapsedMilliseconds -lt 1500) "the stop button works at once ($($watch.ElapsedMilliseconds) ms)"
    Assert ((Use run @{pc=$name;command='1'}) -match 'A person stopped AI agents') 'and nobody gets in again until it is allowed'
    Assert (Get-Process -Id $opened.ProcessId -ErrorAction Ignore) 'what the agent opened for the user stays'
    $null = Send $sharing @{op='stopFeature';feature='AI agents';enabled=$false}
    Assert ((Use run @{pc=$name;command='"back"'}) -match 'back') 'after that it works again'
    $sharing.StandardInput.Close(); $null = $sharing.WaitForExit(15000)
    Assert ((Use run @{pc=$name;command='1'}) -match "can't be reached") 'a PC that is gone is named as such'
    $guest.StandardInput.Close(); $null = $guest.WaitForExit(15000)
    Assert ((Use computers @{}) -match "ChubbyLight isn't running") 'without ChubbyLight on this PC the agent is told so'
    $agent.StandardInput.Close()
    Assert ($agent.WaitForExit(5000)) 'the tool ends with its agent'
} finally {
    foreach ($process in $children) { if (!$process.HasExited) { $process.Kill(); $process.WaitForExit() }; $process.Dispose() }
    if ($opened) { Stop-Process -Id $opened.ProcessId -ErrorAction Ignore }
    Start-Sleep -Milliseconds 300
    [IO.Directory]::Delete("\\?\$folder", $true)
}
