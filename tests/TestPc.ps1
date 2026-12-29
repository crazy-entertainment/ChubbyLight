# Loopback test PCs. The caller owns $children and shuts them down in its finally block.
param([int]$ReplySeconds = 30, [int]$PollMillis = 200)

function Get-TestDiscoveryPort([int]$Count = 1) {
    # Keep discovery listeners outside the default Windows ephemeral range used by reply sockets.
    $ports = @()
    for ($i = 0; $i -lt 20; $i++) {
        $port = Get-Random -Minimum 25000 -Maximum 45000
        if ($port -in $ports) { continue }
        $socket = [Net.Sockets.UdpClient]::new()
        try {
            $socket.Client.Bind([Net.IPEndPoint]::new([Net.IPAddress]::Loopback,$port))
            $ports += $port
            if ($ports.Count -eq $Count) { return $ports }
        } catch [Net.Sockets.SocketException] {
            if ($_.Exception.SocketErrorCode -ne 'AddressAlreadyInUse') { throw }
        } finally { $socket.Dispose() }
    }
    throw 'No free loopback discovery port'
}

function Start-TestProgram($file, $arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new($file)
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardInput = $info.RedirectStandardOutput = $true
    $info.StandardInputEncoding = $info.StandardOutputEncoding = [Text.UTF8Encoding]::new($false)
    foreach ($value in $arguments) { $info.ArgumentList.Add("$value") }
    $process = [Diagnostics.Process]::Start($info)
    $children.Add($process)
    $process
}

function Send($process, $command, $seconds = $ReplySeconds) {
    $process.StandardInput.WriteLine(($command | ConvertTo-Json -Compress -Depth 9))
    $line = $process.StandardOutput.ReadLineAsync().WaitAsync([TimeSpan]::FromSeconds($seconds)).GetAwaiter().GetResult()
    if (!$line) { $null = $process.WaitForExit(2000); throw "$($command.op ?? $command.method): $($process.StartInfo.FileName) closed unexpectedly ($(if ($process.HasExited) { $process.ExitCode }))" }
    $line | ConvertFrom-Json
}

function Wait-State($process, $condition, $what, $seconds = 40) {
    $until = [datetime]::UtcNow.AddSeconds($seconds)
    do {
        $state = Send $process @{op='status'}
        if (& $condition $state) { return $state }
        Start-Sleep -Milliseconds $PollMillis
    } while ([datetime]::UtcNow -lt $until)
    throw "$what (error=$($state.error))"
}
