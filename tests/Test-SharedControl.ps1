# Run on an interactive Windows desktop. The test never moves the pointer or sends keys.
param([Parameter(Mandatory)][string]$Executable)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class ControlLabel {
    struct Rect { public int left, top, right, bottom; }
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string type, string title);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32")] static extern bool IsWindowVisible(IntPtr window);
    [DllImport("user32")] static extern bool GetWindowRect(IntPtr window, out Rect rect);
    [DllImport("user32")] static extern bool SystemParametersInfo(uint action, uint size, out Rect rect, uint flags);
    public static bool Visible(int process) {
        Rect area;
        if (!SystemParametersInfo(48, 0, out area, 0)) throw new Exception("No desktop");
        IntPtr w = IntPtr.Zero;
        while ((w = FindWindowEx(IntPtr.Zero, w, "ChubbyLight.Mark", null)) != IntPtr.Zero) {
            uint pid;
            GetWindowThreadProcessId(w, out pid);
            Rect r;
            if (pid == process && IsWindowVisible(w) && GetWindowRect(w, out r) &&
                r.bottom - r.top > 10 && Math.Abs(r.right - area.right) < 50 && Math.Abs(r.bottom - area.bottom) < 50) return true;
        }
        return false;
    }
}
'@
$info = [Diagnostics.ProcessStartInfo]::new((Resolve-Path $Executable).Path, '--watched')
$info.UseShellExecute = $false
$info.RedirectStandardInput = $info.CreateNoWindow = $true
$child = [Diagnostics.Process]::Start($info)
try {
    # Simulate a watched display that cannot contain the local cursor.
    $state = @{watching=@(@{name='Test phone';number=0});control=0;moving=$false;typing=0;screens=@('other display')}
    foreach ($step in 'typing','idle','typing','virtual') {
        $state.typing = if ($step -eq 'idle') { -1 } else { 0 }
        if ($step -eq 'virtual') { $state.screens = @() }
        $child.StandardInput.WriteLine(($state | ConvertTo-Json -Depth 4 -Compress))
        $expected = $step -eq 'typing'
        $end = [datetime]::UtcNow.AddSeconds(3)
        while ([ControlLabel]::Visible($child.Id) -ne $expected) {
            if ($child.HasExited -or [datetime]::UtcNow -gt $end) { throw "Wrong typing label visibility during $step" }
            Start-Sleep -Milliseconds 40
        }
    }
    'PASS host typing appears on the main screen independently of the pointer and clears on idle or virtual-only sharing'
} finally {
    $child.StandardInput.Close()
    if (!$child.WaitForExit(3000)) { $child.Kill() }
    $child.Dispose()
}
