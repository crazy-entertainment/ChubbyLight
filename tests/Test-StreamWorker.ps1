param([Parameter(Mandatory)][string]$Executable)
$ErrorActionPreference = 'Stop'
$binary = (Resolve-Path -LiteralPath $Executable).Path

function Test-RejectedRequest([string]$name, [string]$line, [string]$extra = '') {
    $start = [Diagnostics.ProcessStartInfo]::new($binary)
    $start.WorkingDirectory = Split-Path $binary
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardInput = $true
    $start.ArgumentList.Add('--chubby-stream')
    if ($extra) { $start.ArgumentList.Add($extra) }
    $child = [Diagnostics.Process]::Start($start)
    try {
        if (!$extra) {
            $bytes = [Text.Encoding]::UTF8.GetBytes($line)
            try { $child.StandardInput.BaseStream.Write($bytes) }
            catch [IO.IOException] { if ($bytes.Length -le 65536) { throw } }
        }
        $child.StandardInput.Close()
        if (!$child.WaitForExit(20000) -or $child.ExitCode -ne 2) {
            throw "$name expected invalid request exit 2, got $($child.ExitCode)"
        }
        Write-Output "PASS $name"
    } finally {
        if (!$child.HasExited) { $child.Kill() }
        $child.Dispose()
    }
}

Test-RejectedRequest 'Missing credentials' "{}`n"
Test-RejectedRequest 'Malformed JSON' "{`n"
Test-RejectedRequest 'Unterminated frame' '{}'
Test-RejectedRequest 'Oversized frame' ((' ' * 65536) + "`n")
Test-RejectedRequest 'Unexpected argument' '' '--extra'
