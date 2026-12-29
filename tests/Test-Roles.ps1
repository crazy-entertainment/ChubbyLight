# PowerShell 7. PCs that chose different features in one Hive, on loopback: one that only writes messages lets in one that streams. What a PC left out isn't there,
# nobody else can change that, and what comes back later starts without the permissions from before. Nothing is streamed and no window opens.
param(
    [Parameter(Mandatory)][string]$Preparer   # The public installer, ChubbyLightSetup.exe of a build
)
$ErrorActionPreference = 'Stop'
$Preparer = (Resolve-Path -LiteralPath $Preparer).Path
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-roles-').FullName
$children = [Collections.Generic.List[Diagnostics.Process]]::new()
. "$PSScriptRoot/TestPc.ps1" -ReplySeconds 20
function Assert($condition, $message) { if (!$condition) { throw "Failed: $message" }; "PASS $message" }
$bit = @{}
foreach ($feature in Get-ChildItem "$PSScriptRoot/../features/*/feature.json" | Get-Content -Raw | ConvertFrom-Json) { $bit[$feature.name] = $feature.bit }
$programs = 0
# A PC gets a new folder with these features. Its identity and rules stay beside it.
function Install-Pc($name, $features) {
    $script:programs++
    $mask = 0
    foreach ($feature in $features) { $mask = $mask -bor $bit[$feature] }
    $file = "$folder/$programs.exe"
    & $Preparer --prepare $mask $file | Out-Host
    $app = "$folder/$name/$programs"
    $null = New-Item -ItemType Directory -Force "$folder/$name"
    & $file --extract $mask $app | Out-Host
    if ($LASTEXITCODE) { throw "Cannot install $features" }
    # The program and its signed list, as an installation keeps them.
    $bytes = [IO.File]::ReadAllBytes($file)
    $size = 108 + [BitConverter]::ToUInt32($bytes, $bytes.Length - 44)
    $code = [BitConverter]::ToUInt32($bytes, $bytes.Length - $size + 24)
    [IO.File]::WriteAllBytes("$app/Runner.exe", $bytes[0..($code - 1)] + $bytes[($bytes.Length - $size)..($bytes.Length - 1)])
    Remove-Item -LiteralPath $file
    $app
}
function Start-Pc($app, $name, $listen, $search) { Start-TestProgram "$app/ChubbyService.exe" 'run',"$folder/$name/device",'127.0.0.1','0',$listen,$search }
function Stop-Pc($process) { $process.StandardInput.Close(); if (!$process.WaitForExit(15000)) { throw 'A PC did not close' } }
function Get-Status($process) { Send $process @{op='status'} }
function Invoke-Agent($app, $tool, $values) {
    $agent = Start-TestProgram "$app/features/AI agents.exe" '--installation','streams'
    $null = Send $agent @{jsonrpc='2.0';id=1;method='initialize';params=@{protocolVersion='2025-06-18';capabilities=@{};clientInfo=@{name='test';title='Test'}}}
    $answer = (Send $agent @{jsonrpc='2.0';id=2;method='tools/call';params=@{name=$tool;arguments=$values}}).result
    $agent.StandardInput.Close()
    $null = $agent.WaitForExit(8000)
    $answer.content.text -join "`n"
}
# A PC that has just started again has another port, and the others need a moment to find it.
function Test-Agent($app, $pattern) {
    for ($i = 0; $i -lt 40; $i++) { $said = Invoke-Agent $app 'computers' @{}; if ($said -match $pattern) { return $true }; Start-Sleep -Milliseconds 500 }
    Write-Host "It said: $said"
    $false
}
try {
    $liveTest = & "$PSScriptRoot/Reserve-StreamPorts.ps1"
    & $Preparer --extract-setup "$folder/setup" | Out-Host
    $file = "$folder/invitation"
    $base = Install-Pc 'nothing' @()
    $writes = Install-Pc 'writes' @('Messenger')
    $streams = Install-Pc 'streams' @('Messenger','Host','Viewer','AI agents')
    $has = { param($app, $pattern) [bool](Get-ChildItem -LiteralPath $app -Recurse -File | Where-Object Name -match $pattern) }
    $engines = '^(ChubbyHost\.exe|Viewer\.dll|SDL|avcodec|avutil|swscale|libplacebo|opus|dav1d)'
    Assert (!(Test-Path "$base/features") -and !(& $has $base $engines) -and !(& $has $base 'Multimedia|windowsmediaplugin')) 'a PC without features has no engine, no player and no features folder'
    Assert (!(& $has $writes $engines) -and (& $has $writes '^Qt6Multimedia\.dll$') -and (Get-ChildItem "$writes/features").Name -join ',' -eq 'Messenger,Messenger.exe') 'one for messages has the player, and nothing that streams'
    Assert ((& $has $streams '^ChubbyHost\.exe$') -and (& $has $streams '^Viewer\.dll$') -and !(Test-Path "$streams/features/Remote.exe")) 'one that streams has both engines and only what it chose'

    # The one for messages starts the Hive and lets the other one in.
    '{"management":"restricted","managementPassword":"","join":"ask","joinPassword":""}' | & "$folder/setup/PrepareHive.exe" prepare-configured "$folder/writes/device" $file | Out-Host
    & "$writes/ChubbyService.exe" activate "$folder/writes/device" $file | Out-Host
    if ($LASTEXITCODE) { throw 'Cannot create the test Hive' }
    $one, $two = Get-TestDiscoveryPort 2
    $founder = Start-Pc $writes 'writes' $one $two
    $state = Get-Status $founder
    Assert (!$state.hosts -and !$state.views -and $state.hive.canManage -and $state.defaultRule -eq 'ask' -and $state.version.features -eq 64 -and $state.version.offered -eq 1023) 'it manages the Hive without streaming anything'
    $welcome = (Send $founder @{op='welcome';phone=$false;command=@{op='copy';password='';revision=$state.hive.revision}}).welcome
    Assert ($welcome.features -eq 64) 'it offers the features it has'
    [IO.File]::WriteAllText("$folder/new", $welcome.file)
    $place = "$folder/streams/joining-$(($welcome.file | ConvertFrom-Json).root)"
    # Setup asks the user of the new PC first.
    $id = '{"rule":"instant","password":"","previews":"blur"}' | & "$streams/ChubbyService.exe" choose $place | Write-Output  # Or PowerShell doesn't wait for it.
    $knock = Start-TestProgram "$streams/ChubbyService.exe" 'fetch',"$folder/new","$folder/streams",'127.0.0.1',$one
    $guest = @((Wait-State $founder { param($s) $s.knocking } 'Nobody knocks').knocking)
    Assert ($guest[0].id -eq $id) 'both PCs show the same code'
    if (!(Send $founder @{op='welcome';guest=$guest[0].id;yes=$true}).ok -or !$knock.WaitForExit(20000) -or $knock.ExitCode -ne 10) { throw 'Not let in' }
    $joining = Start-TestProgram "$streams/ChubbyService.exe" 'enroll',$place,"$folder/new",'127.0.0.1','0',$two,$one
    $null = Wait-State $joining { param($s) $s.active } 'The new PC did not join'
    Stop-Pc $joining
    Move-Item -LiteralPath $place "$folder/streams/device"
    $member = Start-Pc $streams 'streams' $two $one
    $there = Wait-State $member { param($s) $s.computers.Count -and $s.computers[0].online } 'The two PCs did not find each other'
    $here = Wait-State $founder { param($s) $s.computers.Count -and $s.computers[0].online -and $s.computers[0].hosts } 'The other PC does not say that it hosts'
    Assert ($there.defaultRule -eq 'instant' -and $there.previewMode -eq 'blur' -and $here.defaultRule -eq 'ask') 'each PC keeps the rule that was chosen there'
    Assert (!$there.hive.canManage -and !(Send $member @{op='manage';command=@{op='copy';password='';revision=$there.hive.revision}}).ok) 'only the administrator can invite someone'

    # What isn't there can't be used, from either side.
    Assert (!$there.computers[0].hosts -and !$there.computers[0].screens.Count -and !$there.computers[0].canPreview) 'a PC without Host shows nothing of itself'
    $answer = Send $member @{op='connect';id=$here.id}
    $refused = if ($answer.ok) { (Wait-State $member { param($s) $s.error } 'No refusal').error }
    Assert ($refused -eq 'feature:Host:missing' -and !(Get-Status $founder).incoming.Count) 'it refuses streams and says why, without asking anyone'
    Assert (!(Send $founder @{op='connect';id=$there.id}).ok -and !(Get-Status $member).viewers) 'a PC without Viewer asks nobody for a stream'
    Assert (Test-Agent $streams "isn't part of ChubbyLight") 'an agent hears that the other PC has no AI agents'

    # A wish of the administrator is about the version. The features of this PC are nobody else's business.
    $version = [ordered]@{list=$here.version.list; features=1023; built=$here.version.built}
    if (!(Send $founder @{op='manage';command=@{op='update';password='';version=$version;revision=$here.hive.revision}}).ok) { throw 'The wish was refused' }
    $null = Wait-State $member { param($s) $s.hive.update } 'The wish did not arrive'
    Assert (!(Get-Status $member).hive.update.due -and !(Get-Status $founder).hive.update.due) 'asking for a version that is there installs nobody else''s features'

    # The first one adds AI agents later. Nobody may use them until someone there says so.
    Stop-Pc $founder
    $more = Install-Pc 'writes' @('Messenger','AI agents')
    $founder = Start-Pc $more 'writes' $one $two
    $here = Wait-State $founder { param($s) $s.computers.Count -and $s.computers[0].online } 'The founder is gone'
    $null = Wait-State $member { param($s) $s.computers[0].online } 'The founder is gone'
    Assert ($here.features.'AI agents' -and !$here.channels.permissions.'AI agents'.peers.Count) 'added features come without permissions'
    Assert (Test-Agent $streams "doesn't let AI agents") 'and the other PC is refused'
    if (!(Send $founder @{op='allowFeature';feature='AI agents';id=$there.id;enabled=$true}).ok) { throw 'Permission not saved' }
    Assert (Test-Agent $streams 'ready') 'until someone at that PC allows it'
    if (!(Send $founder @{op='receiveFeature';feature='Messenger';id=$there.id;mask=0}).ok) { throw 'Block not saved' }
    Stop-Pc $founder
    $founder = Start-Pc $writes 'writes' $one $two
    $here = Get-Status $founder
    Assert (!$here.channels.permissions.'AI agents'.peers.Count -and $here.channels.permissions.Messenger.refused -contains $there.id) 'removing it ends the permission and keeps what was blocked'
    Stop-Pc $founder
    $founder = Start-Pc $more 'writes' $one $two
    $null = Wait-State $founder { param($s) $s.computers.Count -and $s.computers[0].online } 'The founder is gone'
    $null = Wait-State $member { param($s) $s.computers[0].online } 'The founder is gone'
    Assert (Test-Agent $streams "doesn't let AI agents") 'adding it again needs a new yes'

    # The other one stops hosting. Later it hosts again, and asks first.
    if (!(Send $member @{op='setRule';id=$here.id;rule='instant';password=''}).ok) { throw 'Rule not saved' }
    Stop-Pc $member
    $less = Install-Pc 'streams' @('Messenger','Viewer')
    $member = Start-Pc $less 'streams' $two $one
    $state = Wait-State $member { param($s) $s.computers.Count -and $s.computers[0].online } 'The member is gone'
    Assert (!$state.hosts -and $state.views -and $state.defaultRule -eq 'ask' -and $state.computers[0].rule -eq 'default' -and $state.id -eq $there.id) 'without Host the open rules are gone and the PC is still the same one'
    if (!(Send $member @{op='forgetFeature';feature='Host'}).ok -or (Get-Status $member).previewMode -ne 'normal') { throw 'The settings of Host stayed' }
    Stop-Pc $member
    $member = Start-Pc $streams 'streams' $two $one
    $state = Get-Status $member
    Assert ($state.hosts -and $state.defaultRule -eq 'ask') 'and hosting again starts with a question'

    # Nobody of the Hive can open anything here, whatever they manage.
    $null = Wait-State $member { param($s) $s.computers.Count -and $s.computers[0].online } 'The founder is gone'
    $rules = @{op='configure';management='open';admins=@();managementPassword='';join='instant';joinPassword='';password='';revision=(Get-Status $founder).hive.revision}
    if (!(Send $founder @{op='manage';command=$rules}).ok) { throw 'Rules not saved' }
    $null = Wait-State $member { param($s) $s.hive.mode -eq 'open' } 'The rules did not arrive'
    $state = Get-Status $member
    Assert ($state.defaultRule -eq 'ask' -and !$state.channels.permissions.'AI agents'.peers.Count) 'new rules of the Hive change nothing about access to this PC'
} finally {
    foreach ($process in $children) { if (!$process.HasExited) { try { $process.StandardInput.Close() } catch { }; if (!$process.WaitForExit(8000)) { $process.Kill() } } }
    Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
    if ($liveTest) { $liveTest.Dispose() }
}
