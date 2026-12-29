# "all" builds everything that Setup can install, once. The ticks in Setup only decide which files it copies.
param([ValidateSet('all','host','client','service','test')]$Target = 'all')
$ErrorActionPreference = 'Stop'
# Low priority keeps the PC usable. Compilers inherit it.
(Get-Process -Id $PID).PriorityClass = 'BelowNormal'
$env:CHUBBY_JOBS = [Math]::Clamp([Environment]::ProcessorCount - 4, 1, 12)
$root = Split-Path $PSScriptRoot
$tools = (Resolve-Path "$root/../.devtools").Path
$out = "$tools/ChubbyLight"
$env:TEMP = $env:TMP = "$out/tmp"
New-Item -Force -ItemType Directory $env:TEMP | Out-Null

if ($Target -eq 'test') {
    & "$PSScriptRoot/test.cmd"
    exit $LASTEXITCODE
}

# Upstream configuration steps write into their source tree. Stage outside Git.
# What other steps put into it is kept, or it would be copied and built again every time.
function Stage($source, $destination, [string[]]$keep) {
    $others = if ($keep) { @('/XD') + ($keep | ForEach-Object { [IO.Path]::GetFullPath("$destination/$_") }) }
    robocopy $source $destination /MIR /R:1 /W:1 /NFL /NDL /NJH /NJS /NP @others
    if ($LASTEXITCODE -ge 8) { throw "Cannot stage $source" }
}

if ($Target -in 'all','host') {
    Stage "$root/upstream/sunshine" "$out/src/sunshine" 'chubby','core'
    Stage "$root/host" "$out/src/sunshine/chubby"
    Stage "$root/core" "$out/src/sunshine/core"
    $env:MSYSTEM = 'UCRT64'
    $env:CHERE_INVOKING = '1'
    & "$tools/shared/msys64/usr/bin/bash.exe" -l ("$PSScriptRoot/host.sh".Replace('\','/'))
    if ($LASTEXITCODE) { throw 'Host build failed' }
}

if ($Target -in 'all','client') {
    Stage "$root/upstream/moonlight" "$out/src/moonlight" 'app/chubby','app/qrcodegen','libs/windows'
    $libs = "$out/deps/moonlight-v19"
    if (!(Test-Path "$libs/lib/x64/libcrypto-3-x64.dll")) {
        & "$out/src/moonlight/setup-deps.ps1"
        Stage "$out/src/moonlight/libs/windows" $libs
    }
    Stage $libs "$out/src/moonlight/libs/windows"
    Stage "$root/client" "$out/src/moonlight/app/chubby"
    Stage "$root/upstream/qrcodegen" "$out/src/moonlight/app/qrcodegen"
    & "$PSScriptRoot/client.cmd"
    if ($LASTEXITCODE) { throw 'Client build failed' }
}

if ($Target -in 'all','service') {
    & "$PSScriptRoot/core.cmd"
    if ($LASTEXITCODE) { throw 'Service build or its tests failed' }
}
