# PowerShell 7. Runs copy-test.exe with administrator rights, which it needs for two clipboards that aren't the user's.
param([Parameter(Mandatory)][string]$Test, [Parameter(Mandatory)][string]$Feature)
$ErrorActionPreference = 'Stop'
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-copy-').FullName
try {
    $run = Start-Process (Resolve-Path $Test).Path "`"$((Resolve-Path $Feature).Path)`" `"$folder`"" -Verb RunAs -WindowStyle Hidden -PassThru
    if (!$run.WaitForExit(170000)) { Stop-Process -Id $run.Id -Force; "FAIL it took too long" }
    Get-Content "$folder/report.txt", "$folder/errors.txt" -Encoding utf8
    if ($run.ExitCode) { throw 'Copy and paste failed' }
} finally { Remove-Item -Recurse -Force $folder -ErrorAction SilentlyContinue }
