# Dot-source for the test clients. Only the two disposable installations need elevated changes.
param([ValidateSet('ChubbyLight-Test','ChubbyLight-Follow')]$TestName,
      [ValidateSet('ChangeOwner','RestoreOwner','Interrupt','InterruptChange','InterruptLate','InterruptUpgrade','Cleanup')]$Change)
$ErrorActionPreference = 'Stop'

function Start-Elevated($file, $arguments) { (Start-Process -FilePath $file -ArgumentList $arguments -Verb RunAs -WindowStyle Hidden -Wait -PassThru).ExitCode }
function Invoke-Elevated($file, $arguments) { if ($code = Start-Elevated $file $arguments) { throw "$file failed with $code" } }
# Only a refusal counts. A folder that isn't there would prove nothing.
function Test-Closed([scriptblock]$try) { try { $null = & $try; $false } catch [UnauthorizedAccessException] { $true } }
function Start-Pc($folder, $arguments) {
    Start-TestProgram "$folder/ChubbyService.exe" $arguments
}
function Invoke-TestChange($change) {
    Invoke-Elevated "$PSHOME/pwsh.exe" "-NoProfile -File `"$PSScriptRoot/InstalledTest.ps1`" $name $change"
}

if (!$Change) {
    . "$PSScriptRoot/TestPc.ps1"
    return
}
if (!$TestName) { throw 'Missing test installation' }
$root = Join-Path ([Environment]::GetFolderPath('ProgramFiles')) $TestName
if ((Test-Path $root) -and (Get-Item -LiteralPath $root).LinkType) { throw 'Unexpected test folder link' }
$owner = Join-Path $root 'device/owner'
switch ($Change) {
    ChangeOwner {
        Copy-Item -LiteralPath $owner -Destination "$owner.me"
        Set-Content -LiteralPath $owner -Value 'S-1-5-21-1-2-3-1001' -Encoding ascii
        Restart-Service $TestName
    }
    RestoreOwner {
        Move-Item -LiteralPath "$owner.me" -Destination $owner -Force
        Restart-Service $TestName
    }
    Interrupt {
        Stop-Service $TestName
        if (Test-Path "$root/previous") { Remove-Item -LiteralPath "$root/previous" -Recurse -Force }
        Rename-Item -LiteralPath "$root/current" -NewName 'previous'
    }
    # The same while only the features change.
    InterruptChange {
        Stop-Service $TestName
        Rename-Item -LiteralPath "$root/current" -NewName 'replaced'
    }
    # The new one is in place but doesn't work, and nobody got as far as noticing.
    InterruptLate {
        Stop-Service $TestName
        Copy-Item -LiteralPath "$root/current" "$root/replaced" -Recurse
        Copy-Item "$env:SystemRoot/System32/where.exe" "$root/current/ChubbyService.exe" -Force
    }
    # The same with another version. The last one that worked is "previous" then.
    InterruptUpgrade {
        Stop-Service $TestName
        if (Test-Path "$root/previous") { Remove-Item -LiteralPath "$root/previous" -Recurse -Force }
        Copy-Item -LiteralPath "$root/current" "$root/previous" -Recurse
        Copy-Item "$env:SystemRoot/System32/where.exe" "$root/current/ChubbyService.exe" -Force
        Set-Content -LiteralPath "$root/device/settle" -Value 'new' -NoNewline -Encoding ascii
    }
    Cleanup {
        if (Get-Service $TestName -ErrorAction SilentlyContinue) { throw 'The test service is still installed' }
        if (Test-Path $root) { Remove-Item -LiteralPath $root -Recurse -Force }
        Get-ChildItem -LiteralPath (Split-Path $root) -File -Filter "$TestName-removed-*.exe" | Remove-Item -Force
    }
}
