# PowerShell 7. The runtime is only data here, so a program of Windows stands in for all of it. Only the test runner executes.
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$directory = (New-Item -ItemType Directory -Path $Out).FullName
$runtime = (New-Item -ItemType Directory -Path "$directory/runtime").FullName
$core = "$env:SystemRoot/System32/where.exe"
Copy-Item -LiteralPath $core -Destination "$runtime/Core.exe"
$feature = 'features/Remote.exe'
New-Item -ItemType Directory -Path "$runtime/features" | Out-Null
Copy-Item -LiteralPath "$env:SystemRoot/System32/whoami.exe" -Destination "$runtime/$feature"
$library = 'features/Multiple screens.dll'
Copy-Item -LiteralPath "$env:SystemRoot/System32/hostname.exe" -Destination "$runtime/$library"
$agents = 'features/AI agents.exe'
Copy-Item -LiteralPath "$env:SystemRoot/System32/timeout.exe" -Destination "$runtime/$agents"
$copies = 'features/Copy and paste.exe'
Copy-Item -LiteralPath "$env:SystemRoot/System32/clip.exe" -Destination "$runtime/$copies"
$control = 'features/Shared control.exe'
$voices = 'features/Microphone.exe'
$messages = 'features/Messenger.exe'
$updates = 'features/Hive updates.exe'
# Independently expected bits, in the order Runner lists the files.
$bits = [ordered]@{
    $agents = 1; $copies = 2; $updates = 128; $messages = 64
    $voices = 32; $library = 8; $feature = 4; $control = 16
}
Copy-Item -LiteralPath "$env:SystemRoot/System32/where.exe" -Destination "$runtime/$control"
Copy-Item -LiteralPath "$env:SystemRoot/System32/where.exe" -Destination "$runtime/$voices"
Copy-Item -LiteralPath "$env:SystemRoot/System32/where.exe" -Destination "$runtime/$messages"
Copy-Item -LiteralPath "$env:SystemRoot/System32/where.exe" -Destination "$runtime/$updates"
# Host and Viewer have a folder instead of a file, and a feature can have both.
$hostProgram = 'features/Host/ChubbyHost.exe'
$hostShader = 'features/Host/assets/shaders/one.hlsl'
$viewer = 'features/Viewer/Viewer.dll'
$media = 'features/Messenger/qml/media.dll'
foreach ($name in $hostProgram,$hostShader,$viewer,$media) {
    $null = New-Item -ItemType Directory -Force (Split-Path "$runtime/$name")
    Copy-Item -LiteralPath "$env:SystemRoot/System32/where.exe" -Destination "$runtime/$name"
}
$bits = [ordered]@{
    $agents = 1; $copies = 2; $updates = 128; $hostShader = 256; $hostProgram = 256; $media = 64; $messages = 64
    $voices = 32; $library = 8; $feature = 4; $control = 16; $viewer = 512
}
$tools = @{PrepareUI="$directory/PrepareUI.exe"; PrepareHive="$directory/PrepareHive.exe"}
foreach ($tool in $tools.Values) { Copy-Item -LiteralPath $core -Destination $tool }
New-Item -ItemType Directory -Path "$runtime/qml/QtQuick/Controls" | Out-Null
New-Item -ItemType File -Path "$runtime/empty.txt" | Out-Null
Set-Content -LiteralPath "$runtime/qml/QtQuick/Controls/icon@2x.png","$runtime/qml/QtQuick/qmldir" -Value 'fixture'
# Long signed resources must survive staging, verification and offline recreation.
$longResource = "qml/QtQuick/Controls/" + ('long-name-' * 20) + 'pressed.png'
Set-Content -LiteralPath "$runtime/$longResource" -Value 'nested fixture'
& "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $runtime -Out "$directory/publisher" -Version 7
Copy-Item -LiteralPath "$directory/publisher/ChubbyLightSetup.exe" -Destination $directory

$originalPath = $env:Path
Push-Location -LiteralPath $directory
try {
    $env:Path = "$env:SystemRoot\System32"
    foreach ($tool in 'cl','gcc','dotnet','cmake','msbuild') {
        if (Get-Command $tool -ErrorAction Ignore) { throw "Unexpected tool available: $tool" }
    }
    # Pipe GUI programs to Out-Host so PowerShell waits and captures the exit code.
    $stub = (Get-Item publisher/Runner.exe).Length
    $builder = [IO.File]::ReadAllBytes("$directory/ChubbyLightSetup.exe")
    $outer = 12 + 64
    $footer = 108 + [BitConverter]::ToUInt32($builder, $builder.Length - $outer - 44)
    & .\ChubbyLightSetup.exe --verify-publisher .\ChubbyLightSetup.exe | Out-Host
    if ($LASTEXITCODE) { throw 'Public setup verification failed' }
    $uiOffset = (Get-Item publisher/Publisher.exe).Length
    foreach ($offset in 0,$uiOffset,($uiOffset + (Get-Item $tools.PrepareUI).Length),($builder.Length - $outer),($builder.Length - 1)) {
        $changed = $builder.Clone()
        $changed[$offset] = $changed[$offset] -bxor 1
        [IO.File]::WriteAllBytes("$directory/changed.bin", $changed)
        & .\ChubbyLightSetup.exe --verify-publisher changed.bin 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1) { throw "Accepted changed public setup at $offset" }
    }
    & .\ChubbyLightSetup.exe --extract-setup incomplete 2>$null | Out-Host
    if ($LASTEXITCODE -ne 1 -or (Test-Path incomplete)) { throw 'Incomplete setup left a partial directory' }
    Write-Output 'PASS authenticated public launcher, wizard, helper and lengths'
    $required = @{}
    foreach ($file in Get-ChildItem -LiteralPath $runtime -File -Recurse) {
        $required[[IO.Path]::GetRelativePath($runtime, $file.FullName).Replace('\','/')] = $file.FullName
    }
    foreach ($mask in 0,1,2,4,8,16,32,64,128,256,512,320,1023) {
        $dest = (New-Item -ItemType Directory -Path "$mask").FullName
        $package = Join-Path $dest 'ChubbyLight.exe'
        & .\ChubbyLightSetup.exe --prepare $mask $package | Out-Host
        if ($LASTEXITCODE) { throw "Preparation failed for $mask" }
        & .\ChubbyLightSetup.exe --verify $mask $package | Out-Host
        if ($LASTEXITCODE) { throw "Invalid package for $mask" }
        & $package --extract $mask "$dest/files" | Out-Host
        if ($LASTEXITCODE) { throw "Extraction failed for $mask" }
        $selected = $required.Clone()
        foreach ($name in $bits.Keys) {
            if (!($mask -band $bits[$name])) { $selected.Remove($name) }
        }
        $expected = $stub + $footer
        foreach ($name in $selected.Keys) {
            $path = $selected[$name]
            $expected += (Get-Item -LiteralPath $path).Length
            if ((Get-FileHash -LiteralPath "$dest/files/$name").Hash -cne (Get-FileHash -LiteralPath $path).Hash) {
                throw "Incorrect file $name for $mask"
            }
        }
        $actual = (Get-ChildItem -LiteralPath "$dest/files" -File -Recurse -Force -Name).Replace('\','/')
        if ((Compare-Object @($selected.Keys) @($actual) -CaseSensitive) -or (Get-Item $package).Length -ne $expected) {
            throw "Unexpected content for $mask"
        }
        Write-Output "PASS selection $mask ($expected bytes) including nested files and empty file"
    }

    # The private file asks for administrator rights wherever it was saved, often in Downloads. A library that another
    # program left beside it must never run. Windows would show an error box if it tried to load this one.
    $beside = New-Item -ItemType Directory beside
    Copy-Item 4/ChubbyLight.exe,publisher/Publisher.exe $beside
    # Windows also looks in a folder or manifest named after the program, unless the program carries its own manifest.
    $folders = @($beside) + @('ChubbyLight.exe','Publisher.exe' | ForEach-Object { New-Item -ItemType Directory "$beside/$_.local" })
    foreach ($place in $folders) {
        foreach ($name in 'bcrypt.dll','version.dll','propsys.dll','uxtheme.dll','cryptbase.dll') {
            Copy-Item "$env:SystemRoot/System32/kernelbase.dll" "$place/$name"
        }
    }
    foreach ($program in 'ChubbyLight.exe','Publisher.exe') {
        Set-Content "$beside/$program.manifest" ('<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">' +
            '<file name="bcrypt.dll"/></assembly>')
    }
    Add-Type -Namespace Test -Name Errors -MemberDefinition '[DllImport("kernel32.dll")] public static extern uint SetErrorMode(uint mode);'
    $mode = [Test.Errors]::SetErrorMode(0x8003)
    try {
        & "$beside/ChubbyLight.exe" --verify 4 4/ChubbyLight.exe | Out-Host
        if ($LASTEXITCODE) { throw 'The private file loaded a library from its own folder' }
        & "$beside/Publisher.exe" --verify 4 4/ChubbyLight.exe | Out-Host
        if ($LASTEXITCODE) { throw 'The public installer loaded a library from its own folder' }
    } finally { $null = [Test.Errors]::SetErrorMode($mode) }
    Write-Output 'PASS libraries beside the installer are ignored'

    function Assert-Rejected([string]$label, [byte[]]$bytes, [int]$mask = 4, [string]$verifier = "$directory/ChubbyLightSetup.exe") {
        $probe = Join-Path $directory 'probe.bin'
        [IO.File]::WriteAllBytes($probe, $bytes)
        & $verifier --verify $mask $probe 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1) { throw "Expected rejection: $label" }
        Write-Output "PASS rejected $label"
    }
    # Never run modified packages. Only the original publisher inspects them.
    $all = [IO.File]::ReadAllBytes("$directory/4/ChubbyLight.exe")
    $suffix = $all.Length - $footer
    $featureOffset = $stub + (Get-Item "$runtime/Core.exe").Length + (Get-Item "$runtime/empty.txt").Length
    # The list: format, release, time and count, then for each file its ticks, size, hash, length of the name and name.
    $offsets = [ordered]@{
        runner=0; core=$stub; feature=$featureOffset; last=($suffix - 1); catalog=$suffix; version=($suffix + 4)
        built=($suffix + 8); ticks=($suffix + 20); filename=($suffix + 20 + 4 + 4 + 32 + 2)
        signature=($all.Length - 108); length=($all.Length - 44); checksum=($all.Length - 36)
    }
    foreach ($item in $offsets.GetEnumerator()) {
        $all[$item.Value] = $all[$item.Value] -bxor 1
        Assert-Rejected $item.Key $all
        $all[$item.Value] = $all[$item.Value] -bxor 1
    }
    Assert-Rejected 'wrong selection' $all 8
    $all[-4] = 0
    Assert-Rejected 'a feature nobody ticked' $all 0
    $minimal = [IO.File]::ReadAllBytes("$directory/0/ChubbyLight.exe")
    $minimal[-4] = 4
    Assert-Rejected 'a missing feature' $minimal

    $invite = "$directory/private file.bin"
    $payload = [byte[]]::new(1MB)
    $payload[0] = 0xff
    $payload[-1] = 0x81
    [IO.File]::WriteAllBytes($invite, $payload)
    & .\ChubbyLightSetup.exe --prepare 0 Private.exe $invite | Out-Host
    if ($LASTEXITCODE) { throw 'Preparation with invitation failed' }
    & .\ChubbyLightSetup.exe --verify 0 Private.exe | Out-Host
    if ($LASTEXITCODE) { throw 'Invitation verification failed' }
    & .\Private.exe --extract 0 installed | Out-Host
    if ($LASTEXITCODE -or (Get-FileHash installed/household.bin).Hash -cne (Get-FileHash $invite).Hash -or
        (Test-Path installed/features)) { throw 'Incorrect household extraction' }
    Write-Output 'PASS 1 MiB opaque invitation'
    $privateBytes = [IO.File]::ReadAllBytes("$directory/Private.exe")
    $privateBytes[$privateBytes.Length - $footer - 1] = 0
    Assert-Rejected 'modified invitation' $privateBytes 0
    foreach ($size in 0, (1MB + 1)) {
        [IO.File]::WriteAllBytes($invite, [byte[]]::new($size))
        & .\ChubbyLightSetup.exe --prepare 1 bad.exe $invite 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1 -or (Test-Path bad.exe)) { throw "Accepted $size byte invitation" }
    }
    $before = (Get-FileHash Private.exe).Hash
    & .\ChubbyLightSetup.exe --prepare 0 Private.exe 2>$null | Out-Host
    if ($LASTEXITCODE -ne 1 -or (Get-FileHash Private.exe).Hash -cne $before) { throw 'Overwrote package' }
    & .\Private.exe --extract 0 installed 2>$null | Out-Host
    if ($LASTEXITCODE -ne 1) { throw 'Overwrote extraction directory' }
    & .\Private.exe --extract 4 unexpected 2>$null | Out-Host
    if ($LASTEXITCODE -ne 1 -or (Test-Path unexpected)) { throw 'Extracted unexpected selection' }
    Write-Output 'PASS rejected empty/oversized invitations, existing destinations and wrong extraction selection'
} finally {
    $env:Path = $originalPath
    Pop-Location
}

# The fixture alone accepts arbitrary versions. A household runtime is bound to its release.
Copy-Item -LiteralPath $core -Destination "$runtime/ChubbyService.exe"
& "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $runtime -Out "$directory/mismatch" -Version 4294967295
& "$directory/mismatch/ChubbyLightSetup.exe" --prepare 3 "$directory/mismatch/wrong.exe" 2>$null | Out-Host
if ($LASTEXITCODE -ne 1 -or (Test-Path "$directory/mismatch/wrong.exe")) { throw 'Wrong household release' }
Write-Output 'PASS rejected a different signed release for the household runtime'

# Use a release-matched inventory. The two invitation fixtures are opaque bytes here.
& "$directory/Private.exe" --install 0 "$directory/old" 2>$null | Out-Host
if ($LASTEXITCODE -ne 1 -or (Test-Path "$directory/old")) { throw 'Installed a different fixture release' }
& "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $runtime -Out "$directory/current"
$publisher = "$directory/current/ChubbyLightSetup.exe"
$old = "$directory/original.bin"
$new = "$directory/new invitation.bin"
Set-Content -LiteralPath $old -Value 'original'
Set-Content -LiteralPath $new -Value 'replacement'
# What the service of the installed program asks before it uses a feature.
function Get-Features($runner) {
    $start = [Diagnostics.ProcessStartInfo]::new($runner, '--check-features')
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    $process = [Diagnostics.Process]::Start($start)
    try {
        $answer = $process.StandardOutput.ReadToEnd().Trim()
        if (!$process.WaitForExit(10000) -or $process.ExitCode) { throw 'The feature check failed' }
        # The first line says which version it is.
        if ($answer -cnotmatch '^=[0-9A-F]{64} \d+ \d{10}\s*~1023\s*') { throw "The version or what it offers is missing: $answer" }
        $answer.Substring($Matches[0].Length)
    } finally { $process.Dispose() }
}
function Assert-RepackRejected($runner, $mask, $reason) {
    $bad = "$directory/unexpected.exe"
    & $runner --repack $mask $bad $new 2>$null | Out-Host
    if ($LASTEXITCODE -ne 1 -or (Test-Path $bad)) { throw "Accepted $reason" }
    Write-Output "PASS rejected $reason"
}
try {
    $env:Path = "$env:SystemRoot\System32"
    foreach ($mask in 0,8,320,1023,4) {
        $dest = "$directory/$mask"
        $app = "$dest/current"
        $runner = "$app/Runner.exe"
        $privateFile = "$dest/original.exe"
        $replacement = "$dest/replacement.exe"
        $expected = "$dest/expected.exe"
        & $publisher --prepare $mask $privateFile $old | Out-Host
        if ($LASTEXITCODE) { throw 'Initial file failed' }
        & $privateFile --install $mask $app | Out-Host
        if ($LASTEXITCODE -or (Get-FileHash "$app/household.bin").Hash -cne (Get-FileHash $old).Hash) {
            throw "Installation failed for $mask"
        }
        $wanted = @(foreach ($name in $bits.Keys) { if ($mask -band $bits[$name]) { "+$name" } }) + 'end'
        if (Compare-Object $wanted (@((Get-Features $runner) -split '\s*\n' | Where-Object { $_ }) + 'end') -CaseSensitive) { throw "Wrong features for $mask" }
        foreach ($tool in $privateFile,$runner) {
            & $tool --prepare $mask "$dest/forbidden.exe" $new 2>$null | Out-Host
            if ($LASTEXITCODE -ne 1 -or (Test-Path "$dest/forbidden.exe")) { throw 'Private file allowed preparation' }
            $binary = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($tool))
            if ($binary.Contains([Text.Encoding]::Latin1.GetString([Text.Encoding]::Unicode.GetBytes('--prepare')))) {
                throw 'Private file contains the publisher command'
            }
        }
        $metadata = (Get-Item "$directory/current/Runner.exe").Length + 108 +
            [BitConverter]::ToUInt32([IO.File]::ReadAllBytes($privateFile), (Get-Item $privateFile).Length - 44)
        if ((Get-Item $runner).Length -ne $metadata) { throw 'Unexpected cached data' }
        & $publisher --prepare $mask $expected $new | Out-Host
        if ($LASTEXITCODE) { throw 'Reference preparation failed' }
        & $runner --repack $mask $replacement $new | Out-Host
        if ($LASTEXITCODE -or (Get-FileHash $replacement).Hash -cne (Get-FileHash $expected).Hash) {
            throw "Offline recreation did not match fresh preparation for $mask"
        }
        & $runner --verify $mask $replacement | Out-Host
        if ($LASTEXITCODE) { throw 'Recreated file did not verify' }
        & $replacement --extract $mask "$dest/check" | Out-Host
        if ($LASTEXITCODE -or (Get-FileHash "$dest/check/household.bin").Hash -cne (Get-FileHash $new).Hash) {
            throw "Wrong invitation for $mask"
        }
        & $runner --repack $mask $replacement $old 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1 -or (Get-FileHash $replacement).Hash -cne (Get-FileHash $expected).Hash) {
            throw 'Repacking overwrote an existing file'
        }
        & $replacement --install $mask $app 2>$null | Out-Host
        if ($LASTEXITCODE -ne 1 -or (Get-FileHash "$app/household.bin").Hash -cne (Get-FileHash $old).Hash) {
            throw 'Overwrote an installed tree'
        }
        Write-Output "PASS selection $mask offline recreation matched publisher, new invitation and no overwrite"
    }

    Assert-RepackRejected $runner 1 'wrong installed selection'
    # A file to update another PC with. It carries no invitation, so whoever has it can't join the Hive.
    & $runner --repack 4 "$directory/update.exe" | Out-Host
    & "$directory/update.exe" --extract 4 "$directory/updated" | Out-Host
    if ($LASTEXITCODE -or (Test-Path "$directory/updated/household.bin")) { throw 'A file for updates is wrong or carries an invitation' }
    Write-Output 'PASS a file for updates carries no invitation'
    foreach ($file in 'Core.exe',$feature,'qml/QtQuick/qmldir') {
        $path = "$app/$file"
        $bytes = [IO.File]::ReadAllBytes($path)
        $bytes[-1] = $bytes[-1] -bxor 1
        [IO.File]::WriteAllBytes($path, $bytes)
        Assert-RepackRejected $runner 4 "changed $file"
        # Only the feature itself decides whether it may run.
        if ((Get-Features $runner) -cne ($file -eq $feature ? "-$feature" : "+$feature")) { throw "Wrong features after a change of $file" }
        $bytes[-1] = $bytes[-1] -bxor 1
        [IO.File]::WriteAllBytes($path, $bytes)
    }
    Set-Content -LiteralPath "$app/empty.txt" -Value 'changed'
    Assert-RepackRejected $runner 4 'changed empty file'
    Rename-Item -LiteralPath "$app/empty.txt" -NewName 'missing.txt'
    Assert-RepackRejected $runner 4 'missing empty file'
    # A file that Setup didn't install, a missing one and one that is only a link.
    Copy-Item -LiteralPath $core -Destination "$app/features/Other.exe"
    if ((Get-Features $runner) -cne "+$feature") { throw 'A foreign feature file was offered' }
    Rename-Item -LiteralPath "$app/$feature" -NewName Moved.exe
    if ((Get-Features $runner) -cne "-$feature") { throw 'A missing feature was offered' }
    Rename-Item -LiteralPath "$app/features/Moved.exe" -NewName Remote.exe
    Rename-Item -LiteralPath "$app/features" -NewName elsewhere
    New-Item -ItemType Junction -Path "$app/features" -Target "$app/elsewhere" | Out-Null
    if ((Get-Features $runner) -cne "-$feature") { throw 'A linked feature folder was accepted' }
    Write-Output 'PASS a feature is offered only as Setup installed it, whatever happened to other files'
} finally { $env:Path = $originalPath }

# A PC takes what it lacks from any file of ours that has it.
$env:Path = "$env:SystemRoot\System32"
try {
    function Invoke-Tool($tool, $arguments) {
        $start = [Diagnostics.ProcessStartInfo]::new($tool)
        $start.UseShellExecute = $false; $start.CreateNoWindow = $true; $start.RedirectStandardOutput = $true
        foreach ($value in $arguments) { $start.ArgumentList.Add("$value") }
        $process = [Diagnostics.Process]::Start($start)
        $said = $process.StandardOutput.ReadToEnd().Trim()
        if (!$process.WaitForExit(20000)) { $process.Kill(); throw 'It takes too long' }
        [pscustomobject]@{code=$process.ExitCode; said=$said}
    }
    $parts = (New-Item -ItemType Directory "$directory/parts").FullName
    foreach ($item in @{core=0; messages=64; streaming=768; everything=1023}.GetEnumerator()) {
        & $publisher --prepare $item.Value "$parts/$($item.Key).exe" | Out-Host
        if ($LASTEXITCODE) { throw 'Preparation failed' }
    }
    & $publisher --prepare 0 "$parts/private.exe" $old | Out-Host
    & "$parts/messages.exe" --install 64 "$parts/current" 2>$null | Out-Host
    & "$parts/core.exe" --extract 0 "$parts/base" | Out-Host
    $list = (Invoke-Tool "$parts/core.exe" '--verify',0,"$parts/core.exe").said.Substring(1, 64)
    # From several files, whatever order they come in. The result is what the publisher would have made.
    foreach ($case in @(@{mask=832; from='messages','streaming'}), @(@{mask=832; from='streaming','messages'}), @(@{mask=256; from=,'everything'}), @(@{mask=0; from=@()})) {
        $out = "$parts/made.exe"; $reference = "$parts/reference.exe"
        Remove-Item $out,$reference -ErrorAction SilentlyContinue
        $answer = Invoke-Tool "$parts/private.exe" (@('--assemble',$case.mask,'any',$out) + @($case.from | ForEach-Object { "$parts/$_.exe" }))
        & $publisher --prepare $case.mask $reference | Out-Host
        if ($answer.code -or $answer.said -cnotmatch "^=$list $($case.mask) " -or (Get-FileHash $out).Hash -cne (Get-FileHash $reference).Hash) { throw "Wrong assembly of $($case.mask): $($answer.said)" }
    }
    $answer = Invoke-Tool "$parts/private.exe" '--assemble',833,'any',"$parts/none.exe","$parts/streaming.exe","$directory/changed.bin"
    if ($answer.code -ne 4 -or $answer.said -cne '-65' -or (Test-Path "$parts/none.exe")) { throw "Expected to hear what is missing: $($answer.said)" }
    $answer = Invoke-Tool "$parts/private.exe" '--assemble',64,('0' * 64),"$parts/none.exe","$parts/messages.exe"
    if ($answer.code -ne 4 -or (Test-Path "$parts/none.exe")) { throw 'Took another version than the one that was asked for' }
    Write-Output 'PASS features come together from any files of the same version, and it says what is missing'
    # The public installer has everything as well. Its ranges are enough for a download.
    $all = [IO.File]::ReadAllBytes($publisher)
    $answer = Invoke-Tool "$parts/private.exe" '--ranges',64,832,$publisher
    $lines = @($answer.said -split '\s*\n')
    if ($answer.code -or $lines[0] -cnotmatch "^=$list 1023 " -or $lines.Count -ne 3) { throw "Wrong ranges: $($answer.said)" }
    $partial = [byte[]]::new($all.Length)
    $tail = 65536
    [Array]::Copy($all, $all.Length - $tail, $partial, $all.Length - $tail, $tail)
    [IO.File]::WriteAllBytes("$parts/partial.exe", $partial)
    if ((Invoke-Tool "$parts/private.exe" '--assemble',64,'any',"$parts/none.exe","$parts/partial.exe").code -ne 4) { throw 'Took a feature that was never downloaded' }
    foreach ($line in $lines | Select-Object -Skip 1) { $start, $size = [long[]]($line -split ' '); [Array]::Copy($all, $start, $partial, $start, $size) }
    [IO.File]::WriteAllBytes("$parts/partial.exe", $partial)
    Remove-Item "$parts/made.exe"
    if ((Invoke-Tool "$parts/private.exe" '--assemble',64,'any',"$parts/made.exe","$parts/partial.exe").code -or (Get-FileHash "$parts/made.exe").Hash -cne (Get-FileHash "$parts/messages.exe").Hash) { throw 'A partial download is not enough' }
    $start, $size = [long[]]($lines[1] -split ' ')
    $partial[$start + 100] = $partial[$start + 100] -bxor 1
    [IO.File]::WriteAllBytes("$parts/partial.exe", $partial)
    if ((Invoke-Tool "$parts/private.exe" '--assemble',64,'any',"$parts/none.exe","$parts/partial.exe").said -cne '-64') { throw 'Accepted a changed download' }
    Write-Output 'PASS a download only needs the end of a file and the ranges of what was chosen, and a changed one is refused'
    # A newer version brings its own base, and an older one is never taken.
    Start-Sleep -Seconds 2
    & "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $runtime -Out "$directory/newer" -Key "$directory/newer.key"
    & "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $runtime -Out "$directory/older" -Key "$directory/newer.key"
    & "$directory/newer/ChubbyLightSetup.exe" --prepare 0 "$parts/older.exe" | Out-Host
    & "$directory/older/ChubbyLightSetup.exe" --prepare 64 "$parts/newer.exe" | Out-Host
    Remove-Item "$parts/made.exe"
    $answer = Invoke-Tool "$parts/older.exe" '--assemble',64,'any',"$parts/made.exe","$parts/messages.exe","$parts/newer.exe"
    if ($answer.code -or (Get-FileHash "$parts/made.exe").Hash -cne (Get-FileHash "$parts/newer.exe").Hash) { throw "Expected the newer version: $($answer.said)" }
    # Nothing that is already here fits to it, so a download needs all that was chosen.
    $whole = (Invoke-Tool "$parts/older.exe" '--ranges',0,64,"$parts/newer.exe").said
    if ($whole -cne (Invoke-Tool "$parts/older.exe" '--ranges',64,64,"$parts/newer.exe").said -or @($whole -split '\s*\n').Count -lt 3) { throw "Wrong ranges of a newer version: $whole" }
    & "$directory/newer/ChubbyLightSetup.exe" --prepare 64 "$parts/old features.exe" | Out-Host
    & "$directory/older/ChubbyLightSetup.exe" --prepare 0 "$parts/new core.exe" | Out-Host
    if ((Invoke-Tool "$parts/new core.exe" '--assemble',64,'any',"$parts/none.exe","$parts/old features.exe").code -ne 4) { throw 'Took an older version' }
    Write-Output 'PASS a newer version is taken as a whole, an older one and one from a stranger never'
} finally { $env:Path = $originalPath }

# A public installer without the files of the features can't offer them. The base works on its own.
$plain = "$directory/plain"
Copy-Item -LiteralPath $runtime -Destination $plain -Recurse
Remove-Item -LiteralPath "$plain/features" -Recurse
& "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $plain -Out "$directory/small"
$publisher = "$directory/small/ChubbyLightSetup.exe"
foreach ($mask in 1,2,4,8,16,32,64,128,256,512,12) {
    & $publisher --prepare $mask "$directory/unexpected.exe" 2>$null | Out-Host
    if ($LASTEXITCODE -ne 1 -or (Test-Path "$directory/unexpected.exe")) { throw 'Offered a feature without its file' }
}
& $publisher --prepare 0 "$directory/small/0.exe" $old | Out-Host
if ($LASTEXITCODE) { throw 'The base needs a feature' }
foreach ($bad in '1024','1300','2147483648','4294967296','08','1a','-1') {
    & $publisher --prepare $bad "$directory/unexpected.exe" 2>$null | Out-Host
    if ($LASTEXITCODE -ne 1 -or (Test-Path "$directory/unexpected.exe")) { throw "Accepted selection $bad" }
}
# An optional file outside its folder, or a file there that belongs to no feature, would be a mistake of ours.
New-Item -ItemType Directory "$plain/features" | Out-Null
Copy-Item -LiteralPath $core -Destination "$plain/features/Unknown.exe"
& "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $plain -Out "$directory/unknown"
& "$directory/unknown/ChubbyLightSetup.exe" --prepare 0 "$directory/unexpected.exe" 2>$null | Out-Host
if ($LASTEXITCODE -ne 1 -or (Test-Path "$directory/unexpected.exe")) { throw 'Accepted a feature file without a tick' }
Write-Output 'PASS a missing feature file, unknown selections and files without a tick are refused'

# What an installed PC decides about the next version. Its own program checks it, so both need the same key.
$key = "$directory/key.bin"
$next = "$directory/next"
Copy-Item -LiteralPath $runtime -Destination $next -Recurse
Copy-Item -LiteralPath "$env:SystemRoot/System32/hostname.exe" -Destination "$next/Core.exe"
& "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $runtime -Out "$directory/first" -Key $key
& "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $next -Out "$directory/second" -Key $key
& "$PSScriptRoot/New-TestPublisher.ps1" @tools -RuntimeDir $next -Out "$directory/stranger"
foreach ($version in 'first','second','stranger') {
    & "$directory/$version/ChubbyLightSetup.exe" --prepare 4 "$directory/$version/4.exe" | Out-Host
    if ($LASTEXITCODE) { throw "Preparation of $version failed" }
}
function Get-Version($checker, $file) {
    $line = & $checker --verify 4 $file 2>$null | Out-String
    if ($LASTEXITCODE) { $null } else { $line.Trim() }
}
$own = Get-Version "$directory/first/4.exe" "$directory/first/4.exe"
$other = Get-Version "$directory/first/4.exe" "$directory/second/4.exe"
if ($other -cnotmatch '^=[0-9A-F]{64} 4 \d{10}\s+~\d+$' -or $other -ceq $own) { throw "The next version was not recognised: $other" }
if (Get-Version "$directory/first/4.exe" "$directory/stranger/4.exe") { throw 'Accepted a version from another publisher' }
$changed = [IO.File]::ReadAllBytes("$directory/second/4.exe")
$changed[$changed.Length / 2] = $changed[$changed.Length / 2] -bxor 1
[IO.File]::WriteAllBytes("$directory/changed.exe", $changed)
if (Get-Version "$directory/first/4.exe" "$directory/changed.exe") { throw 'Accepted a changed version' }
$plainKey = [Text.Encoding]::Latin1.GetString([IO.File]::ReadAllBytes($key))
if ($plainKey.Contains([Text.Encoding]::Latin1.GetString([byte[]](0x2a,0x86,0x48,0xce,0x3d,2,1)))) { throw 'The key lies on the disk unprotected' }
Write-Output 'PASS an installed version only accepts the next one from the same publisher, and unchanged'
