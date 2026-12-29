# PowerShell 7. Build from a clean runtime staging tree. Without -Key the publisher only lives for this build, so no other version
# trusts it. PCs only follow an update that was signed with the same key as the version they have.
using namespace System.Security.Cryptography
param(
    [Parameter(Mandatory)][string]$RuntimeDir,
    [Parameter(Mandatory)][string]$Out,
    [Parameter(Mandatory)][string]$PrepareUI,
    [Parameter(Mandatory)][string]$PrepareHive,
    [ValidateRange(1,4294967295)][uint32]$Version = 1,
    # A file for the key, made on first use. Only this Windows user on this PC can read it. Never put it into Git or a package.
    [string]$Key
)
$ErrorActionPreference = 'Stop'
$runtime = (Resolve-Path -LiteralPath $RuntimeDir).Path
$entries = Get-ChildItem -LiteralPath $runtime -Recurse -Force
if ($entries | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }) { throw 'Runtime contains a link' }
$files = @($entries | Where-Object { !$_.PSIsContainer } | Sort-Object FullName)
if (!$files.Count -or $files.Count -gt 65534) { throw 'Invalid runtime file count' }
if ($files | Where-Object Name -in 'household.bin','Runner.exe','Publisher.exe','PrepareUI.exe','PrepareHive.exe','ChubbyLightSetup.exe') {
    throw 'Keep setup tools, runner and invitations out of the runtime tree'
}
# The files of a feature only come along if it was chosen. All others belong to the base.
$optional = @{}
[uint32]$offered = 0x80000000L
foreach ($feature in Get-ChildItem "$PSScriptRoot/../../features/*/feature.json" | Get-Content -Raw | ConvertFrom-Json) {
    foreach ($file in $files) {
        $name = [IO.Path]::GetRelativePath($runtime, $file.FullName).Replace('\','/')
        if ($name -cnotlike "features/$($feature.name)/*" -and $name -cne "features/$($feature.name)$($file.Extension)") { continue }
        $optional[$name] = $feature.bit
        $offered = $offered -bor $feature.bit
    }
}

$ui = Get-Item -LiteralPath $PrepareUI
$helper = Get-Item -LiteralPath $PrepareHive
if ($ui.Name -cne 'PrepareUI.exe' -or $helper.Name -cne 'PrepareHive.exe') { throw 'Wrong setup tools' }
$directory = (New-Item -ItemType Directory -Path $Out).FullName
$oldTmp = $env:TMP
$oldTemp = $env:TEMP
Push-Location -LiteralPath $directory
try {
    $env:TEMP = $env:TMP = $directory
    $signer = [ECDsaCng]::new(256)
    try {
        if ($Key -and (Test-Path -LiteralPath $Key)) {
            $secret = [ProtectedData]::Unprotect([IO.File]::ReadAllBytes($Key), $null, 'CurrentUser')
            $signer.ImportPkcs8PrivateKey($secret, [ref]$null)
        } elseif ($Key) {
            $secret = $signer.ExportPkcs8PrivateKey()
            [IO.File]::WriteAllBytes($Key, [ProtectedData]::Protect($secret, $null, 'CurrentUser'))
        }
        if ($Key) { [Array]::Clear($secret) }
        $public = $signer.Key.Export([CngKeyBlobFormat]::EccPublicBlob)
        Set-Content -LiteralPath publisher.h -Value "static unsigned char publisher[] = {$($public -join ',')};"
        & "$PSScriptRoot/build.cmd"
        if ($LASTEXITCODE) { throw 'Runner build failed' }

        $writer = [IO.BinaryWriter]::new([IO.File]::Open((Join-Path $directory 'ChubbyLightSetup.tmp'), 'CreateNew'))
        $catalog = [IO.BinaryWriter]::new([IO.MemoryStream]::new())
        try {
            $lengths = foreach ($file in (Get-Item Publisher.exe),$ui,$helper) {
                if ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) { throw 'Unexpected setup link' }
                $stream = $file.OpenRead()
                try {
                    if ($stream.Length -lt 64 -or $stream.Length -gt [uint32]::MaxValue -or
                        $stream.ReadByte() -ne 77 -or $stream.ReadByte() -ne 90) { throw "Invalid setup tool $file" }
                    $stream.Position = 0
                    $stream.CopyTo($writer.BaseStream)
                    [uint32]$stream.Length
                } finally { $stream.Dispose() }
            }
            $catalog.Write([Text.Encoding]::ASCII.GetBytes('CLP8'))
            $catalog.Write($Version)
            $catalog.Write([uint64][DateTimeOffset]::UtcNow.ToUnixTimeSeconds())
            $catalog.Write([uint32]($files.Count + 1))
            foreach ($file in @((Get-Item Runner.exe)) + $files) {
                $name = if ($file.Name -ceq 'Runner.exe') { $file.Name }
                        else { [IO.Path]::GetRelativePath($runtime, $file.FullName).Replace('\','/') }
                if ($name.Length -gt 1024 -or $name -cmatch '[^A-Za-z0-9._ +@()/\-]') { throw "Invalid name $name" }
                $source = $file.OpenRead()
                try {
                    $catalog.Write([uint32]($optional[$name] ?? 0))
                    $catalog.Write([uint32]$source.Length)
                    $catalog.Write([SHA256]::HashData($source))
                    $catalog.Write([uint16]$name.Length)
                    $catalog.Write([Text.Encoding]::ASCII.GetBytes($name))
                    $source.Position = 0
                    $source.CopyTo($writer.BaseStream)
                } finally { $source.Dispose() }
            }
            $inventory = $catalog.BaseStream.ToArray()
            if ($inventory.Length -gt 16MB) { throw 'Inventory too large' }
            $writer.Write($inventory)
            $writer.Write($signer.SignData($inventory, [HashAlgorithmName]::SHA256, [DSASignatureFormat]::IeeeP1363FixedFieldConcatenation))
            $writer.Write([uint32]$inventory.Length)
            $writer.Write([uint32]0)
            $writer.Write([SHA256]::HashData([byte[]]@()))
            $writer.Write($offered)
            foreach ($size in $lengths) { $writer.Write([uint32]$size) }
            $writer.Flush()
            if ($writer.BaseStream.Length -gt [uint32]::MaxValue) { throw 'Publisher too large' }
            $writer.BaseStream.Position = 0
            $digest = [SHA256]::HashData($writer.BaseStream)
            $writer.Write($signer.SignHash($digest, [DSASignatureFormat]::IeeeP1363FixedFieldConcatenation))
        } finally {
            $catalog.Dispose()
            $writer.Dispose()
        }
        Rename-Item -LiteralPath ChubbyLightSetup.tmp -NewName ChubbyLightSetup.exe
    } finally { $signer.Dispose() }
} finally {
    $env:TMP = $oldTmp
    $env:TEMP = $oldTemp
    Pop-Location
}
