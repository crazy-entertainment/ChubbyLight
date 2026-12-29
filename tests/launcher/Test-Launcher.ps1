# PowerShell 7. Runs the real launcher against a stand-in service and checks every visible frame of a stream's
# opening and closing. Needs an interactive desktop. Uses only the chosen monitor and never the mouse or keyboard.
param(
    [Parameter(Mandatory)][string]$ClientDir,
    [Parameter(Mandatory)][string]$Service,
    [Parameter(Mandatory)][string]$Out,
    [string]$Monitor = '\\.\DISPLAY1',
    [switch]$Windowed
)
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $Out) { throw 'Use a new output directory' }
$root = New-Item -ItemType Directory -Path (Join-Path $Out 'app')
$null = New-Item -ItemType Junction -Path "$root/client" -Target (Resolve-Path -LiteralPath $ClientDir).Path
Copy-Item -LiteralPath $Service -Destination "$root/ChubbyService.exe"
$null = New-Item "$root/features/Viewer/Viewer.dll" -Force  # Without "Viewer" there are no computers to open. Nothing loads it here.
$peer = 'pc-' + ('A' * 64)
$monitors = @{$peer = @{fullscreen = !$Windowed}} | ConvertTo-Json -Compress
('[General]' + "`n" + 'monitors="' + $monitors.Replace('"','\"') + '"') | Set-Content -LiteralPath "$Out/preferences.ini"
Add-Type -AssemblyName System.Windows.Forms, UIAutomationClient, UIAutomationTypes
Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class LauncherTest {
    [DllImport("user32")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hh, uint flags);
    delegate bool Each(IntPtr h, IntPtr data);
    [DllImport("user32")] static extern bool EnumWindows(Each each, IntPtr data);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint id);
    [DllImport("user32", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowW(string name, string title);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, System.Text.StringBuilder text, int size);
    public static IntPtr Find(uint process, string title) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, d) => {
            GetWindowThreadProcessId(h, out var id);
            var text = new System.Text.StringBuilder(64);
            GetWindowTextW(h, text, 64);
            if (id == process && text.ToString() == title) found = h;
            return found == IntPtr.Zero;
        }, IntPtr.Zero);
        return found;
    }
}
'@
$screen = [Windows.Forms.Screen]::AllScreens | Where-Object DeviceName -eq $Monitor
if (!$screen) { throw "Missing monitor $Monitor" }
$env:CHUBBY_TEST_MONITOR = $Monitor
$log = $env:CHUBBY_TEST_LOG = Join-Path (Resolve-Path $Out) 'frames.txt'
$exe = "$root/client/ChubbyLight.exe"
function Wait-For($seconds, [scriptblock]$check, $what) {
    for ($until = [datetime]::UtcNow.AddSeconds($seconds); [datetime]::UtcNow -lt $until; Start-Sleep -Milliseconds 60) {
        if ($value = & $check) { return $value }
    }
    throw "Timed out waiting for $what"
}
# Start hidden, so nothing appears on another monitor first.
$app = Start-Process -FilePath $exe -ArgumentList '--tray' -PassThru
try {
    $window = Wait-For 60 { $h = [LauncherTest]::Find($app.Id, 'ChubbyLight'); if ($h -ne [IntPtr]::Zero) { $h } } 'the launcher'
    $b = $screen.Bounds
    $null = [LauncherTest]::SetWindowPos($window, [IntPtr]::Zero, $b.X, $b.Y, [Math]::Max(900, [Math]::Min(1280, $b.Width)), [Math]::Max(600, [Math]::Min(800, $b.Height)), 0x14)
    Start-Process -FilePath $exe -Wait
    $name = [Windows.Automation.PropertyCondition]::new([Windows.Automation.AutomationElement]::NameProperty, 'Stream from Studio')
    $play = Wait-For 15 { [Windows.Automation.AutomationElement]::FromHandle($window).FindFirst('Descendants', $name) } 'the test PC'
    # Windows leaves a launcher without keyboard focus behind the test backdrop. Swap them.
    $null = [LauncherTest]::SetWindowPos([LauncherTest]::FindWindowW('ChubbyLight.Fake0', [NullString]::Value), $window, 0, 0, 0, 0, 0x13)
    Start-Sleep -Milliseconds 1200  # its preview arrives
    $play.GetCurrentPattern([Windows.Automation.InvokePattern]::Pattern).Invoke()
    $null = Wait-For 20 { (Test-Path $log) -and ((Get-Content $log -Tail 1) -eq 'end') } 'the recording'
} finally {
    if (!$app.HasExited) { $app.Kill($true) }
    [IO.Directory]::Delete("$root/client")
}
if ((Get-Content $log -TotalCount 1) -eq 'tinted') { throw 'Another program changes the colors of the screen, for example f.lux. This test needs them as they are' }
$frames = foreach ($line in Get-Content $log) {
    if ($line -match '^frame (\d+) (\d+) (\d+) (\d+) (\d+) (\d+) (\d+)$') {
        [pscustomobject]@{at=[int]$Matches[1];stream=[int]$Matches[2];preview=[int]$Matches[3];desktop=[int]$Matches[4];black=[int]$Matches[5];last=[int]$Matches[6]}
    } elseif ($line -like 'event*') { Write-Output $line | Out-Host }
}
function Get-Event($text, [switch]$Optional) {
    $match = Select-String -LiteralPath $log -Pattern "^event (\d+) $text"
    if ($match) { return [int]$match.Matches[0].Groups[1].Value }
    if (!$Optional) { throw "Missing event: $text" }
}
$first = Get-Event 'first picture'
if ($text = Get-Event 'not covered in time' -Optional) { "The launcher needed too long at $text ms" }
$closing = Get-Event 'closing'
$fails = @()
function Assert($ok, $message) { if ($ok) { "PASS $message" } else { $script:fails += $message; "FAIL $message" } }
$gaps = for ($i = 1; $i -lt $frames.Count; $i++) { $frames[$i].at - $frames[$i-1].at }
"Recorded $($frames.Count) frames, longest gap $(($gaps | Measure-Object -Maximum).Maximum) ms"
$covered = if ($Windowed) { 30 } else { 95 }
$full = $covered - 20  # the dark lower part, the tip and the shortcut guide cover part of the opening picture
$opening = $frames | Where-Object { $_.at -lt $first -and $_.stream -lt 5 }
$grown = ($opening | Where-Object preview -ge $full | Select-Object -First 1).at
Assert ($null -ne $grown -and $grown -le 900) "The clicked preview grew to its full size (after $grown ms)"
$waiting = $opening | Where-Object { $_.at -ge $grown }
Assert (!($waiting | Where-Object { $_.preview -lt $full - 3 })) 'It stayed until the stream appeared, even after the host changed its screens'
Assert (!($frames | Where-Object black -gt 20)) 'No black frame at any time'
Assert (!($frames | Where-Object desktop -gt 3)) 'The desktop never showed through'
$live = ($frames | Where-Object { $_.at -ge $first -and $_.stream -ge 40 } | Select-Object -First 1).at
Assert ($null -ne $live -and $live - $first -le 100) "The stream was visible $($live - $first) ms after its first picture"
# The dark bar with the shortcut and the tip covers a part of the stream at first.
$seen = $frames | Where-Object { $_.at -ge $live -and $_.at -lt $closing }
$most = ($seen | Measure-Object stream -Maximum).Maximum
$clear = ($seen | Where-Object { $_.stream -ge $most - 1 } | Select-Object -First 1).at - $first
Assert ($clear -ge 300 -and $clear -le 1100) "The bar faded over the stream, which was clear after $clear ms"
$closed = Get-Event 'closed'
Assert ($closed - $closing -le 350) "The stream closed $($closed - $closing) ms after it was asked to"
$after = $frames | Where-Object at -gt $closing
# Once the stream is gone it may shrink at once, but only that far in two frames.
Assert (!($after | Where-Object { ($_.at -le $closed -and $_.last -lt $covered - 5) -or ($_.at -le $closed + 30 -and $_.last -lt $covered * 0.7) })) 'Its last picture was already in its place'
$small = ($after | Where-Object { $_.at -gt $closed -and $_.last -lt $covered - 15 } | Select-Object -First 1).at
# The dark strip with the name covers a part of the tile, and the next preview replaces the picture soon.
$tile = ($frames | Select-Object -Last 1).preview
Assert ($tile -gt 0 -and $null -ne $small) 'The picture shrank and a live preview was visible at the end'
$settled = ($after | Where-Object { $_.at -gt $small -and [Math]::Abs($_.last + $_.preview - $tile) -le 3 } | Select-Object -First 1)
Assert ($settled -and $settled.at - $closed -le 1100) "It shrank back into its tile within $($settled.at - $closed) ms"
$replaced = ($after | Where-Object { $_.at -gt $closed -and $_.preview -ge $tile - 3 } | Select-Object -First 1).at
$arrival = $after | Where-Object { $_.at -gt $closed -and $_.at -lt $replaced -and $_.last } | Select-Object -Last 1
Assert ($null -ne $replaced -and $arrival -and $arrival.last -le $tile + 12) 'It was still that last picture when it arrived'
Assert (!($after | Where-Object { $_.at -gt $replaced -and $_.last -ge 5 })) 'The next preview replaced it once and for all'
if ($fails) { throw "$($fails.Count) launcher checks failed" }
