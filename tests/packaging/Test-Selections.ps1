# Installs every selection from a fresh runtime folder. They only differ in the files of the features that were ticked.
param(
    [Parameter(Mandatory)][string]$Stage,
    [string]$Publisher = "$Stage-publisher/ChubbyLightSetup.exe",
    # Split the selections over several processes to finish sooner. Without any it takes none, all, each feature alone and all but each.
    [int[]]$Selection
)
$ErrorActionPreference = 'Stop'
$features = Get-ChildItem "$PSScriptRoot/../../features/*/feature.json" | Get-Content -Raw | ConvertFrom-Json
if (!$Selection.Count) {
    $all = ($features.bit | Measure-Object -Sum).Sum
    $Selection = @(0, $all) + $features.bit + ($features.bit | ForEach-Object { $all - $_ })
}
$Publisher = (Resolve-Path -LiteralPath $Publisher).Path
$Stage = [IO.Path]::GetFullPath($Stage, $PWD.Path)
$base = (Resolve-Path -LiteralPath $Stage).Path
function Get-ComponentHash($path) {
    $stream = [IO.File]::OpenRead($path)
    try { [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream)) }
    finally { $stream.Dispose() }
}
$common = @{}
foreach ($file in Get-ChildItem -LiteralPath $base -Recurse -File -Force) {
    $common[[IO.Path]::GetRelativePath($base,$file.FullName)] = Get-ComponentHash $file.FullName
}
foreach ($mask in $Selection) {
    $folder = [IO.Directory]::CreateTempSubdirectory('chubby-selection-')
    try {
        $root = $folder.FullName
        $app = "$root/app"
        $private = "$root/ChubbyLight.exe"
        $sample = "$root/sample.bin"
        Set-Content -LiteralPath $sample -Value 'offline selection test'
        & $Publisher --prepare $mask $private $sample | Out-Host
        if ($LASTEXITCODE) { throw "Preparation failed for $mask" }
        & $Publisher --verify $mask $private | Out-Host
        if ($LASTEXITCODE) { throw "Verification failed for $mask" }
        & $private --install $mask $app | Out-Host
        if ($LASTEXITCODE) { throw "Install failed for $mask" }
        $user = [Security.Principal.WindowsIdentity]::GetCurrent().User
        foreach ($path in $app, "$app/client/ChubbyLight.exe", "$app/ChubbyService.exe", "$app/Runner.exe", "$app/household.bin") {
            $rules = (Get-Acl -LiteralPath $path).GetAccessRules($true, $true, [Security.Principal.SecurityIdentifier])
            if ($rules.Count -ne 1 -or $rules[0].IdentityReference -ne $user -or
                $rules[0].AccessControlType -ne 'Allow' -or $rules[0].FileSystemRights -ne 'FullControl') {
                throw "Expected private access for the installing user at $path"
            }
        }
        $left = ($features | Where-Object { !($mask -band $_.bit) }).name
        $expected = @{}
        foreach ($name in $common.Keys) {
            # A feature is a program with this name, a folder with this name, or both.
            if (!$name.StartsWith('features\') -or [IO.Path]::GetFileNameWithoutExtension($name.Split('\')[1]) -cnotin $left) { $expected[$name] = $common[$name] }
        }
        $expected['household.bin'] = Get-ComponentHash $sample
        # Runner.exe carries the signed inventory and trailer. The installer has
        # exactly those bytes plus the selected files and the sample invitation.
        $installed = Get-ChildItem -LiteralPath $app -File -Recurse -Force
        $actual = $installed | ForEach-Object { [IO.Path]::GetRelativePath($app, $_.FullName) }
        if (Compare-Object (@($expected.Keys) + 'Runner.exe') $actual -CaseSensitive) { throw "Wrong file list for $mask" }
        $bytes = ($installed | Measure-Object Length -Sum).Sum
        if ((Get-Item -LiteralPath $private).Length -ne $bytes) { throw "Unexpected installer payload for $mask" }
        foreach ($name in $expected.Keys) {
            if ((Get-ComponentHash "$app/$name") -cne $expected[$name]) { throw "Wrong $name for $mask" }
        }
        & "$app/Runner.exe" --repack $mask "$root/repacked.exe" $sample | Out-Host
        if ($LASTEXITCODE -or (Get-ComponentHash "$root/repacked.exe") -cne (Get-ComponentHash $private)) {
            throw "Offline recreation changed selection $mask"
        }
        Write-Output "PASS selection $mask, $bytes bytes, $($actual.Count) files and identical offline recreation"
    } finally { $folder.Delete($true) }
}
