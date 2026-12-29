# PowerShell 7. Setup gets features from the page of another PC, on loopback, and from files. Nothing gets installed and no window opens.
param(
    [Parameter(Mandatory)][string]$Preparer,  # ChubbyLightSetup.exe of a build
    [Parameter(Mandatory)][string]$Service,   # ChubbyService.exe
    [Parameter(Mandatory)][string]$Tool       # components-test.exe from tests/client/build.cmd
)
$ErrorActionPreference = 'Stop'
$Preparer, $Service, $Tool = $Preparer, $Service, $Tool | ForEach-Object { (Resolve-Path -LiteralPath $_).Path }
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-components-').FullName
$pages = [Collections.Generic.List[Diagnostics.Process]]::new()
function Assert($condition, $message) { if (!$condition) { throw "Failed: $message" }; "PASS $message" }
function New-File($mask, $file) { & $Preparer --prepare $mask $file | Out-Null; if ($LASTEXITCODE) { throw 'Preparation failed' } }
# As "Add device" offers it: the small program, and beside it the features that this PC has.
function Start-Page($name, $mask) {
    $null = New-Item -ItemType Directory "$folder/$name"
    New-File 0 "$folder/$name/ChubbyLight.exe"
    New-File $mask "$folder/$name/features.exe"
    $socket = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0); $socket.Start(); $port = $socket.LocalEndpoint.Port; $socket.Stop()
    $info = [Diagnostics.ProcessStartInfo]::new($Service)
    $info.UseShellExecute = $false; $info.CreateNoWindow = $info.RedirectStandardInput = $info.RedirectStandardOutput = $true
    foreach ($value in 'offer',"$folder/$name/ChubbyLight.exe",'127.0.0.1',$port) { $info.ArgumentList.Add($value) }
    $page = [Diagnostics.Process]::Start($info)
    $pages.Add($page)
    "http://127.0.0.1:$($page.StandardOutput.ReadLine())/features.exe"
}
# Like the releases on GitHub: another address first, and never the end of a file without its exact place.
function Start-Release($file) {
    $socket = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback, 0); $socket.Start(); $port = $socket.LocalEndpoint.Port; $socket.Stop()
    $script:release = Start-ThreadJob -ArgumentList $file,$port {
        param($file, $port)
        $bytes = [IO.File]::ReadAllBytes($file)
        $server = [Net.HttpListener]::new(); $server.Prefixes.Add("http://localhost:$port/"); $server.Start()
        try {
            while ($true) {
                $wait = $server.GetContextAsync(); while (!$wait.Wait(200)) { }
                $question = $wait.Result.Request; $answer = $wait.Result.Response
                if ($question.Url.AbsolutePath -ne '/file') { $answer.Redirect("http://localhost:$port/file") }
                elseif ($question.Headers['Range'] -match '^bytes=(\d+)-(\d+)$') {
                    [long]$first = $Matches[1]; $last = [Math]::Min([long]$Matches[2], $bytes.Length - 1)
                    $answer.StatusCode = 206; $answer.AddHeader('Content-Range', "bytes $first-$last/$($bytes.Length)")
                    $answer.ContentLength64 = $last - $first + 1; $answer.OutputStream.Write($bytes, $first, $last - $first + 1)
                } else { $answer.StatusCode = 501 }
                $answer.Close()
            }
        } finally { $server.Close() }
    }
    while (!(Test-Connection localhost -TcpPort $port -TimeoutSeconds 1 -Quiet)) { if ($release.State -eq 'Failed') { throw 'No test server' }; Start-Sleep -Milliseconds 50 }
    "http://localhost:$port/ChubbyLightSetup.exe"
}
function Get-Components($mask, $list, [string[]]$sources) {
    Remove-Item "$folder/got.exe" -ErrorAction SilentlyContinue
    & $Tool "$folder/private.exe" $mask $list "$folder/got.exe" @sources | ConvertFrom-Json
}
function Test-Got($mask) {
    Remove-Item "$folder/wanted.exe" -ErrorAction SilentlyContinue
    New-File $mask "$folder/wanted.exe"
    (Get-FileHash "$folder/got.exe").Hash -ceq (Get-FileHash "$folder/wanted.exe").Hash
}
try {
    New-File 0 "$folder/private.exe"
    $list = ((& "$folder/private.exe" --verify 0 "$folder/private.exe" | Out-String).Trim().TrimStart('=') -split ' ')[0]
    $messages = Start-Page 'messages' 64
    $answer = Get-Components 64 'any' $messages
    Assert ($answer.complete -and (Test-Got 64)) "a feature comes from the other PC ($($answer | ConvertTo-Json -Compress))"
    Assert ($answer.loaded -gt 0 -and $answer.loaded -lt 5MB) "and nothing else is downloaded ($([Math]::Round($answer.loaded / 1e6, 1)) MB)"
    $answer = Get-Components 832 'any' $messages
    Assert ($answer.missing -eq 768 -and !$answer.offline) "it says what the other PC doesn't have either ($($answer | ConvertTo-Json -Compress))"
    $answer = Get-Components 832 'any' $messages,(Start-Page 'streams' 768)
    Assert ($answer.complete -and (Test-Got 832)) 'the rest comes from the next one'
    $answer = Get-Components 832 'any' $messages,$Preparer
    Assert ($answer.complete -and !$answer.loaded -and (Test-Got 832)) 'what lies on this PC needs no download'
    $answer = Get-Components 64 $list $messages
    Assert ($answer.complete -and (Test-Got 64)) 'an update names the version it needs'
    $answer = Get-Components 64 ('0' * 64) $messages
    Assert ($answer.missing -eq 64 -and !$answer.loaded) 'and takes nothing of another one'
    $answer = Get-Components 64 $list (Start-Release $Preparer)
    Assert ($answer.complete -and (Test-Got 64) -and $answer.loaded -lt 5MB) "a release on GitHub has it, too ($($answer | ConvertTo-Json -Compress))"
    $answer = Get-Components 64 'any' 'http://127.0.0.1:9/features.exe'
    Assert ($answer.missing -eq 64 -and $answer.offline) 'it knows when nobody answers'
    $file = [IO.File]::ReadAllBytes("$folder/messages/features.exe")
    $row = (& "$folder/private.exe" --ranges 64 64 "$folder/messages/features.exe" | Out-String).Trim() -split '\s*\n'
    $start = [long]($row[1] -split ' ')[0]
    $file[$start + 100] = $file[$start + 100] -bxor 1
    [IO.File]::WriteAllBytes("$folder/messages/features.exe", $file)
    $answer = Get-Components 64 'any' $messages
    Assert ($answer.missing -eq 64) 'a changed download is refused'
} finally {
    if ($release) { $release | Stop-Job -PassThru | Remove-Job }
    foreach ($page in $pages) { $page.StandardInput.Close(); if (!$page.WaitForExit(5000)) { $page.Kill() } }
    Remove-Item -LiteralPath $folder -Recurse -Force
}
