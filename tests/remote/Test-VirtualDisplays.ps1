# A test with real displays: it turns this PC's screens off for a moment. Run it only on a free desktop with the SudoVDA
# driver. It talks to Remote.exe exactly as the service does. -Monitors adds displays that stand for further monitors, with
# places of their own. -Crash ends Remote.exe in the middle, and Windows alone has to bring everything back.
param([Parameter(Mandatory)][string]$Remote, [ValidateRange(1,8)][int]$Count = 1, [ValidateRange(0,3)][int]$Monitors = 0, [switch]$Beside, [switch]$Crash)
$ErrorActionPreference = 'Stop'
$path = (Get-Item -LiteralPath $Remote).FullName
if (Get-Process Remote,LogonUI -ErrorAction SilentlyContinue) { throw 'Virtual displays are already in use, or nobody is signed in' }
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Linq; using System.Runtime.InteropServices; using System.Threading;
public static class Shown {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] struct Device { public int Size; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Text; public int Flags; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Id, Key; }
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)] public struct Mode { [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name; public short A, B, Size, Extra; public int Fields, X, Y, Turned, Fixed;
        public short C, D, E, F, G; [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Form; public short Log; public int Bits, Width, Height, Flags, Rate, H, I, J, K, L, M, N, O; }
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern bool EnumDisplayDevicesW(string name, int index, ref Device device, int flags);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern bool EnumDisplaySettingsExW(string name, int which, ref Mode mode, int flags);
    [DllImport("user32", CharSet = CharSet.Unicode)] static extern int ChangeDisplaySettingsExW(string name, ref Mode mode, IntPtr window, int flags, IntPtr extra);
    // Monitor, place, size, pictures per second and rotation of every screen that is on.
    public static string[] Screens() {
        var list = new List<string>(); var d = new Device { Size = Marshal.SizeOf(typeof(Device)) };
        for (int i = 0; EnumDisplayDevicesW(null, i, ref d, 0); ++i) {
            if ((d.Flags & 1) == 0) continue;
            var m = new Mode { Size = (short)Marshal.SizeOf(typeof(Mode)) }; EnumDisplaySettingsExW(d.Name, -1, ref m, 0);
            var monitor = new Device { Size = d.Size }; EnumDisplayDevicesW(d.Name, 0, ref monitor, 1);
            list.Add(monitor.Id + " at " + m.X + "," + m.Y + " " + m.Width + "x" + m.Height + " " + m.Rate + " Hz turned " + m.Turned + ((d.Flags & 4) != 0 ? " main" : ""));
        }
        list.Sort(StringComparer.Ordinal); return list.ToArray();
    }
    // Moves a screen, as someone would in the Windows settings.
    public static void Place(string[] original, int index, int x, int y) {
        var d = new Device { Size = Marshal.SizeOf(typeof(Device)) }; int found = 0;
        for (int i = 0; EnumDisplayDevicesW(null, i, ref d, 0); ++i) {
            if ((d.Flags & 1) == 0 || (d.Flags & 4) != 0) continue;
            var monitor = new Device { Size = d.Size };
            if (!EnumDisplayDevicesW(d.Name, 0, ref monitor, 1) || String.IsNullOrEmpty(monitor.Id)) throw new Exception("Unknown monitor");
            if (original.Any(s => s.StartsWith(monitor.Id + " at ", StringComparison.OrdinalIgnoreCase)) || found++ != index) continue;
            var m = new Mode { Size = (short)Marshal.SizeOf(typeof(Mode)) }; EnumDisplaySettingsExW(d.Name, -1, ref m, 0); m.X = x; m.Y = y; m.Fields = 0x20;
            var result = ChangeDisplaySettingsExW(d.Name, ref m, IntPtr.Zero, 1, IntPtr.Zero); if (result != 0) throw new Exception("Could not move a screen: " + result); return;
        }
        throw new Exception("Cannot identify the added monitor");
    }
}
public sealed class Monitors : IDisposable {
    [DllImport("cfgmgr32", CharSet = CharSet.Unicode)] static extern int CM_Get_Device_Interface_List_SizeW(out int size, ref Guid id, string device, int flags);
    [DllImport("cfgmgr32", CharSet = CharSet.Unicode)] static extern int CM_Get_Device_Interface_ListW(ref Guid id, string device, char[] list, int size, int flags);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)] static extern Microsoft.Win32.SafeHandles.SafeFileHandle CreateFileW(string name, uint access, int share, IntPtr security, int how, int flags, IntPtr template);
    [DllImport("kernel32", SetLastError = true)] static extern bool DeviceIoControl(Microsoft.Win32.SafeHandles.SafeFileHandle h, uint code, byte[] input, int size, byte[] output, int room, out int bytes, IntPtr overlapped);
    static uint Code(uint function) { return (0x22u << 16) | (function << 2); }
    readonly Microsoft.Win32.SafeHandles.SafeFileHandle adapter; readonly List<byte[]> added = new List<byte[]>(); readonly Timer ping;
    public Monitors(int count) {
        var id = new Guid("e5bcc234-1e0c-418a-a0d4-ef8b7501414d"); int size, bytes; CM_Get_Device_Interface_List_SizeW(out size, ref id, null, 0); var list = new char[size]; CM_Get_Device_Interface_ListW(ref id, null, list, size, 0);
        adapter = CreateFileW(new string(list).Split('\0')[0], 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero); if (adapter.IsInvalid) throw new Exception("No SudoVDA driver");
        for (int i = 0; i < count; ++i) {
            var guid = new Guid(0x43484255, 0x4242, (short)(0x4C00 + i), 1, 2, 3, 4, 5, 6, 7, 8).ToByteArray(); var request = new byte[56];
            BitConverter.GetBytes(1280 + 160 * i).CopyTo(request, 0); BitConverter.GetBytes(720 + 90 * i).CopyTo(request, 4); BitConverter.GetBytes(60000).CopyTo(request, 8); guid.CopyTo(request, 12);
            System.Text.Encoding.ASCII.GetBytes("Monitor " + i).CopyTo(request, 28); System.Text.Encoding.ASCII.GetBytes("Test " + i).CopyTo(request, 42);
            if (!DeviceIoControl(adapter, Code(0x800), request, 56, new byte[12], 12, out bytes, IntPtr.Zero)) throw new Exception("Could not add a monitor"); added.Add(guid);
            if (ping == null) ping = new Timer(_ => { int n; DeviceIoControl(adapter, Code(0x888), null, 0, null, 0, out n, IntPtr.Zero); }, null, 0, 500);
        }
    }
    // The driver does this by itself once nobody asks for our displays any more. Here somebody does, for the monitors.
    public void TakeOurs() { for (byte i = 0; i < 8; ++i) { int n; DeviceIoControl(adapter, Code(0x801), new Guid(0x43484255, 0x4242, 0x594c, (byte)'I', (byte)'G', (byte)'H', (byte)'T', 0, 0, 0, i).ToByteArray(), 16, null, 0, out n, IntPtr.Zero); } }
    public void Dispose() { if (ping != null) ping.Dispose(); int n; foreach (var guid in added) DeviceIoControl(adapter, Code(0x801), guid, 16, null, 0, out n, IntPtr.Zero); adapter.Dispose(); }
}
'@
function Wait-Screens($what, [scriptblock]$check, $seconds = 15) {
    $watch = [Diagnostics.Stopwatch]::StartNew()
    while (!(& $check)) { if ($watch.Elapsed.TotalSeconds -gt $seconds) { throw "$what`: $([Shown]::Screens() -join ' | ')" }; Start-Sleep -Milliseconds 50 }
    $watch.ElapsedMilliseconds
}
function Test-Same($a, $b) { !(Compare-Object @($a) @($b)) }
$first = [Shown]::Screens(); $further = $null; $child = $null
try {
    if ($Monitors) {
        $further = [Monitors]::new($Monitors)
        $null = Wait-Screens 'The further monitors did not appear' { [Shown]::Screens().Count -eq $first.Count + $Monitors }
        Start-Sleep 1
        # Left of the main screen, above it and so on, which Windows would never choose by itself.
        [Shown]::Place($first, 0, -1280, 100)
        if ($Monitors -gt 1) { [Shown]::Place($first, 1, 200, -810) }
        Start-Sleep 1
    }
    $before = [Shown]::Screens(); "before: $($before -join ' | ')"
    $orders = @(1..$Count | ForEach-Object { @{width=1280;height=720;fps=60} })
    $watch = [Diagnostics.Stopwatch]::StartNew()
    $start = [Diagnostics.ProcessStartInfo]::new($path)
    $start.UseShellExecute = $false; $start.CreateNoWindow = $true
    $start.RedirectStandardInput = $start.RedirectStandardOutput = $true
    $child = [Diagnostics.Process]::Start($start)
    $child.StandardInput.WriteLine((@{orders=$orders;beside=[bool]$Beside} | ConvertTo-Json -Compress -Depth 5)); $child.StandardInput.Flush()
    $read = $child.StandardOutput.ReadLineAsync()
    for ($n = 0; !$read.Wait(100) -and $n -lt 200; ++$n) { $child.StandardInput.Write("`n"); $child.StandardInput.Flush() }
    if (!$read.IsCompleted) { throw 'No answer' }
    $answer = $read.Result | ConvertFrom-Json
    if ($answer.reason -or $answer.screens.Count -ne $Count) { throw "Expected $Count displays, got $($read.Result)" }
    "PASS $Count virtual display(s) after $($watch.ElapsedMilliseconds) ms"
    $child.StandardInput.Write("`n"); $child.StandardInput.Flush()
    $during = [Shown]::Screens()
    if ($Beside) {
        if ($during.Count -ne $before.Count + $Count -or ($before | Where-Object { $during -cnotcontains $_ })) { throw "The existing screens changed: $($during -join ' | ')" }
    } elseif ($during.Count -ne $Count) { throw "A real screen stayed on: $($during -join ' | ')" }
    if ($Crash) { $child.Kill(); if ($further) { $further.TakeOurs() } } else { $child.StandardInput.Close() }
    $time = Wait-Screens 'The screens are not as before' { Test-Same $before ([Shown]::Screens()) }
    "PASS everything is as before after $time ms"
    if (!$child.WaitForExit(30000)) { throw 'Remote is still busy' }
    if (!$Crash -and $child.ExitCode) { throw "Remote reported $($child.ExitCode)" }
    Start-Sleep 2
    if (!(Test-Same $before ([Shown]::Screens()))) { throw "It did not stay that way: $([Shown]::Screens() -join ' | ')" }
    'PASS and it stays that way'
} finally {
    if ($child) { if (!$child.HasExited) { $child.Kill() }; $child.Dispose() }
    if ($further) { $further.Dispose() }
    $null = Wait-Screens 'The first screens did not return' { Test-Same $first ([Shown]::Screens()) }
}
