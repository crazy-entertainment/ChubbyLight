# PowerShell 7. Talks to the host program directly, in place of the service and of viewers: a stranger, an admitted PC and one
# that has just been removed. Only on loopback. For a few seconds the host captures the main screen, but nothing is shown or kept.
param([Parameter(Mandatory)][string]$HostDir)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.Diagnostics; using System.IO; using System.IO.Pipes; using System.Linq;
using System.Net; using System.Net.Security; using System.Net.Sockets; using System.Security.Cryptography; using System.Security.Cryptography.X509Certificates; using System.Text; using System.Threading;

// The service's end of the two pipes.
public sealed class TestHost : IDisposable {
    readonly Process process; readonly AnonymousPipeServerStream status = new(PipeDirection.In, HandleInheritability.Inheritable);
    readonly StringBuilder told = new(); readonly object gate = new(); string[] admitted = Array.Empty<string>(); bool paused, silent = true; readonly Timer timer;  // Like the service, it says nothing before the host is ready.
    public bool Running => !process.HasExited;
    public bool Started(string id) { lock (told) return told.ToString().Contains(id); }
    public void Forget() { lock (told) told.Clear(); }
    public int Released { get { lock (told) return told.ToString().Split(new string('0', 64)).Length - 1; } }
    public TestHost(string exe, string config) {
        var start = new ProcessStartInfo(exe) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardInput = true, RedirectStandardOutput = true, WorkingDirectory = Path.GetDirectoryName(exe) };
        start.ArgumentList.Add(config); process = Process.Start(start); process.OutputDataReceived += (_, _) => { }; process.BeginOutputReadLine();
        var input = process.StandardInput.BaseStream;
        input.Write(BitConverter.GetBytes(status.ClientSafePipeHandle.DangerousGetHandle().ToInt64())); input.Write(new byte[332]); input.Flush();
        var reader = new Thread(() => { var b = new byte[256]; int n; try { while ((n = status.Read(b)) > 0) lock (told) told.Append(Encoding.ASCII.GetString(b, 0, n)); } catch { } }) { IsBackground = true }; reader.Start();
        timer = new Timer(_ => Tell(), null, 0, 500);
    }
    [System.Runtime.InteropServices.DllImport("kernel32")] static extern ulong GetTickCount64();  // .NET's own clock is finer and would be ahead.
    void Tell() { lock (gate) { if (silent) return; try { process.StandardInput.BaseStream.Write(Encoding.ASCII.GetBytes((paused ? "CLW " : "CL1 ") + GetTickCount64() + string.Concat(admitted.Select(a => " " + a)) + "\n")); process.StandardInput.BaseStream.Flush(); } catch { } } }
    public void Admit(params string[] ids) { lock (gate) { admitted = ids; paused = false; silent = false; } Tell(); }
    public void Pause() { lock (gate) paused = true; Tell(); }
    public void Silence() { lock (gate) silent = true; }
    public void Dispose() { timer.Dispose(); try { process.StandardInput.Close(); } catch { } if (!process.WaitForExit(12000)) { process.Kill(); process.WaitForExit(); } }
}

// One viewer with a certificate of its own. It never hangs up by itself, as a stubborn one would. The host does so after an answer.
public sealed class TestViewer : IDisposable {
    public readonly X509Certificate2 Certificate; public readonly string Id; readonly int port; TcpClient client; SslStream stream; string body = "", desktop = "1", ping = "";
    readonly byte[] key = RandomNumberGenerator.GetBytes(16); uint sequence; UdpClient video;
    public TestViewer(int httpsPort) {
        port = httpsPort; using var key = RSA.Create(2048);
        using var made = new CertificateRequest("CN=viewer", key, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1).CreateSelfSigned(DateTimeOffset.UtcNow.AddDays(-1), DateTimeOffset.UtcNow.AddDays(1));
        Certificate = X509CertificateLoader.LoadPkcs12(made.Export(X509ContentType.Pfx), null); Id = Convert.ToHexString(SHA256.HashData(Certificate.RawData));
    }
    public TestViewer Connect() {
        Close(); client = new TcpClient("127.0.0.1", port) { ReceiveTimeout = 15000 };
        stream = new SslStream(client.GetStream(), false, (_, _, _, _) => true);
        stream.AuthenticateAsClient(new SslClientAuthenticationOptions { TargetHost = "host", ClientCertificates = new X509CertificateCollection { Certificate }, LocalCertificateSelectionCallback = (_, _, _, _, _) => Certificate }); return this;
    }
    // The status in the answer, or 0 if the host hung up. Answers one question per connection.
    public int Get(string path) {
        try {
            stream.Write(Encoding.ASCII.GetBytes($"GET {path} HTTP/1.1\r\nHost: host\r\nConnection: keep-alive\r\n\r\n")); var head = new StringBuilder(); int b;
            while (!head.ToString().EndsWith("\r\n\r\n")) { if ((b = stream.ReadByte()) < 0) return 0; head.Append((char)b); }
            var length = head.ToString().Split("\r\n").Where(l => l.StartsWith("Content-Length:", StringComparison.OrdinalIgnoreCase)).Select(l => int.Parse(l[15..])).FirstOrDefault();
            var data = new byte[length]; stream.ReadExactly(data); body = Encoding.UTF8.GetString(data); var at = body.IndexOf("status_code=\"");
            return at < 0 ? -1 : int.Parse(body[(at + 13)..body.IndexOf('"', at + 13)]);
        } catch (IOException) { return 0; }
    }
    public int Launch(string otherKey = null, string more = "&corever=1", string app = null, string verb = "launch") =>
        Get($"/{verb}?uniqueid=1&appid={app ?? desktop}&mode=1280x720x30&additionalStates=1&sops=0&rikey={otherKey ?? Convert.ToHexString(key)}&rikeyid=1&localAudioPlayMode=0{more}");
    // Like Moonlight: a viewer looks for the desktop, the first one launches it and the others resume it.
    public string Programs() { Get("/applist"); var at = body.IndexOf("<ID>"); if (at > 0) desktop = body[(at + 4)..body.IndexOf('<', at + 4)]; return string.Join(",", body.Split("<AppTitle>").Skip(1).Select(t => t[..t.IndexOf('<')])); }
    public int Join() => Launch(verb: "resume");
    public int Start() { Connect(); Programs(); return Connect().Launch() == 200 || Connect().Join() == 200 ? 200 : 0; }

    // The encrypted conversation about the stream. The host takes one message per connection.
    public TcpClient Dial() => new TcpClient("127.0.0.1", port + 26) { ReceiveTimeout = 3000 };
    byte[] Nonce(uint number, char side) { var iv = new byte[12]; BitConverter.GetBytes(number).CopyTo(iv, 0); iv[10] = (byte)side; iv[11] = (byte)'R'; return iv; }
    static byte[] Big(uint value) { var bytes = BitConverter.GetBytes(value); Array.Reverse(bytes); return bytes; }
    public string Say(TcpClient line, string request, string content = "") {
        var number = ++sequence; var text = Encoding.ASCII.GetBytes($"{request} RTSP/1.0\r\nCSeq: {number}\r\nHost: 0.0.0.0\r\n" + (content == "" ? "" : $"Content-length: {content.Length}\r\n") + "\r\n" + content);
        using var cipher = new AesGcm(key, 16); var secret = new byte[text.Length]; var tag = new byte[16]; cipher.Encrypt(Nonce(number, 'C'), text, secret, tag);
        try {
            var net = line.GetStream(); net.Write([.. Big(0x80000000u | (uint)text.Length), .. Big(number), .. tag, .. secret]);
            var head = new byte[24]; net.ReadExactly(head); Array.Reverse(head, 0, 4); Array.Reverse(head, 4, 4); secret = new byte[BitConverter.ToUInt32(head) & 0x7fffffff]; net.ReadExactly(secret);
            text = new byte[secret.Length]; cipher.Decrypt(Nonce(BitConverter.ToUInt32(head, 4), 'H'), secret, head.AsSpan(8, 16), text); return Encoding.ASCII.GetString(text);
        } catch (IOException) { return ""; } finally { line.Dispose(); }
    }
    public void Setup() { var reply = Say(Dial(), "SETUP streamid=video/0/0"); var at = reply.IndexOf("X-SS-Ping-Payload:"); ping = at < 0 ? "" : reply[(at + 18)..reply.IndexOf('\r', at)].Trim(); }
    // 7 asks for encrypted picture, sound and input. 6 leaves out the input.
    public string Announce(TcpClient line, int encryption = 7) => Say(line, "ANNOUNCE streamid=control/13/0", string.Concat(new[] { "x-nv-audio.surround.numChannels:2", "x-nv-audio.surround.channelMask:3",
        "x-nv-audio.surround.AudioQuality:0", "x-nv-general.useReliableUdp:13", "x-nv-video[0].packetSize:1392", "x-ml-general.featureFlags:3", $"x-ss-general.encryptionEnabled:{encryption}", "x-nv-video[0].clientViewportHt:720",
        "x-nv-video[0].clientViewportWd:1280", "x-nv-video[0].maxFPS:30", "x-nv-vqos[0].bw.maximumBitrateKbps:5000", "x-nv-video[0].videoEncoderSlicesPerFrame:1", "x-nv-video[0].maxNumReferenceFrames:1" }.Select(l => "a=" + l + "\r\n")));
    // On a busy PC the first one takes its time.
    public bool SeesPicture() { for (var i = 0; i < 40; ++i) if (Watch(200) > 0) return true; return false; }
    // Asks for the picture like Moonlight and counts what arrives.
    public int Watch(int milliseconds) {
        video ??= new UdpClient(new IPEndPoint(IPAddress.Loopback, 0)); var count = 0; var from = new IPEndPoint(IPAddress.Loopback, 0);
        for (var until = Environment.TickCount64 + milliseconds; Environment.TickCount64 < until; Thread.Sleep(10)) {
            video.Send([.. Encoding.ASCII.GetBytes(ping.PadRight(16)[..16]), 0, 0, 0, 1], 20, "127.0.0.1", port + 14);
            try { while (video.Available > 0) { video.Receive(ref from); ++count; } } catch (SocketException) { }
        }
        return count;
    }
    void Close() { stream?.Dispose(); client?.Dispose(); }
    public void Dispose() { Close(); video?.Dispose(); }
}
public static class TestPort {
    public static bool Open(int port) { try { using var c = new TcpClient("127.0.0.1", port); return true; } catch (SocketException) { return false; } }
    // The host hangs up at once on this port unless a launch is waiting for its viewer.
    public static bool Waiting(int port) { using var c = new TcpClient("127.0.0.1", port) { ReceiveTimeout = 700 }; try { return c.GetStream().ReadByte() >= 0; } catch (IOException e) when (e.InnerException is SocketException { SocketErrorCode: SocketError.TimedOut }) { return true; } catch (IOException) { return false; } }
}
'@
$source = (Resolve-Path -LiteralPath $HostDir).Path
$folder = [IO.Directory]::CreateTempSubdirectory('chubby-admission-')
$viewers = [Collections.Generic.List[IDisposable]]::new()
$refused = 401, 0  # The host hangs up right after a refusal, so the answer may get lost and only the hang-up arrives.
function Assert($ok, $what) { if (!$ok) { throw "Failed: $what" }; "PASS $what" }
function Wait-For($seconds, [scriptblock]$check, $what) { for ($until = [datetime]::UtcNow.AddSeconds($seconds); [datetime]::UtcNow -lt $until; Start-Sleep -Milliseconds 50) { if (& $check) { return } }; throw "Timed out: $what" }
function New-Viewer { $v = [TestViewer]::new($https); $viewers.Add($v); $v }
try {
    $port = Get-Random -Minimum 30000 -Maximum 39000; $https = $port - 5; $rtsp = $port + 21
    $null = New-Item -ItemType Directory "$folder/host/config/0"
    Get-ChildItem -LiteralPath $source | Where-Object Name -ne 'config' | Copy-Item -Recurse -Destination "$folder/host"
    '{"root":{"uniqueid":"11111111-2222-3333-4444-555555555555","named_devices":[]}}' | Set-Content -NoNewline "$folder/host/config/0/sunshine_state.json"
    # The desktop writes down what the host makes of the wish to move the sound to the viewer.
    @{env=@{}; apps=@(@{name='Desktop'; 'prep-cmd'=@(@{do="cmd /c set SUNSHINE_CLIENT_HOST_AUDIO > `"$folder/sound.txt`""; undo=''})})} | ConvertTo-Json -Depth 5 | Set-Content -NoNewline "$folder/host/config/0/apps.json"
    @"
log_path = 0/sunshine.log
file_state = 0/sunshine_state.json
credentials_file = 0/sunshine_state.json
file_apps = 0/apps.json
pkey = 0/credentials/cakey.pem
cert = 0/credentials/cacert.pem
sunshine_name = ChubbyLight
bind_address = 127.0.0.1
port = $port
address_family = ipv4
upnp = disabled
install_steam_audio_drivers = disabled
dd_configuration_option = disabled
system_tray = disabled
lan_encryption_mode = 2
wan_encryption_mode = 2
mouse = disabled
keyboard = disabled
controller = disabled
stream_audio = disabled
"@ | Set-Content "$folder/host/config/0/sunshine.conf"
    $sunshine = [TestHost]::new("$folder/host/ChubbyHost.exe", 'config/0/sunshine.conf'); $viewers.Add($sunshine)
    Wait-For 40 { [TestPort]::Open($https) } 'the host to answer'
    Assert (![TestPort]::Open($port) -and ![TestPort]::Open($port + 1)) 'no port without encryption and no settings page'

    $a = New-Viewer; $b = New-Viewer; $stranger = New-Viewer
    Assert ($a.Connect().Get('/serverinfo') -ne 200 -and $a.Connect().Launch() -ne 200 -and ![TestPort]::Waiting($rtsp)) 'before the service admits anyone, nobody gets in'
    $sunshine.Admit($a.Id)
    Wait-For 3 { $a.Connect().Get('/serverinfo') -eq 200 } 'an admitted PC to get in'
    Assert ($stranger.Connect().Get('/serverinfo') -in $refused -and $stranger.Connect().Launch() -in $refused -and $stranger.Connect().Get('/applist') -in $refused -and ![TestPort]::Waiting($rtsp)) 'a stranger gets nothing while someone else is admitted'
    Assert ($a.Connect().Get('/pair?phrase=getservercert') -notin 200,0 -and $a.Connect().Get('/cancel') -notin 200,0) 'nobody can pair by hand or end the streams of others'
    Assert ($a.Connect().Launch('0011') -ne 200 -and $a.Connect().Launch('0011' + '-' * 28) -ne 200 -and $a.Connect().Launch($null, '') -ne 200 -and
            $a.Connect().Launch($null, '&corever=1', '7') -ne 200 -and $a.Connect().Launch($null, '&corever=1', '0') -ne 200 -and ![TestPort]::Waiting($rtsp) -and $sunshine.Running) 'a launch without encryption, with a broken key or for another program is refused'

    # Two connect at the same time. Each launch belongs to whoever asked for it.
    $sunshine.Admit($a.Id, $b.Id); Start-Sleep -Milliseconds 300
    Assert ($a.Connect().Programs() -ceq 'Desktop' -and $b.Connect().Programs() -ceq 'Desktop') 'the desktop is the only thing to start'
    $null = $a.Connect(); $null = $b.Connect()
    Assert ($b.Get('/serverinfo') -eq 200 -and $a.Launch() -eq 200 -and [TestPort]::Waiting($rtsp)) 'an admitted PC can start'
    Assert ((Get-Content "$folder/sound.txt") -match '=true') 'the sound of this PC stays on, whatever the viewer wants'
    $sunshine.Admit($a.Id); Start-Sleep -Milliseconds 400
    Assert ([TestPort]::Waiting($rtsp)) 'removing one PC leaves the start of another one alone'
    $null = $a.Connect(); $sunshine.Admit($b.Id); Start-Sleep -Milliseconds 700
    Assert (![TestPort]::Waiting($rtsp)) 'a start that was still waiting ends with the access'
    Assert ($a.Join() -in $refused -and $a.Connect().Get('/serverinfo') -in $refused -and $a.Connect().Launch() -in $refused -and ![TestPort]::Waiting($rtsp)) 'an open connection is worth nothing once its PC is removed'
    Assert ($b.Connect().Join() -eq 200 -and [TestPort]::Waiting($rtsp)) 'the next one can start at once'

    # With a picture. It ends with the access, whatever is still open.
    $sunshine.Admit($a.Id, $b.Id); Start-Sleep -Milliseconds 200; $b.Setup()
    Assert ($b.Announce($b.Dial(), 6) -match ' 403 ') 'a stream whose input would not be encrypted is refused'
    Assert ($b.Announce($b.Dial()) -match ' 200 ' -and $b.SeesPicture() -and $sunshine.Started($b.Id)) 'an admitted PC gets a picture'
    $sunshine.Admit($a.Id); $null = $b.Watch(600)
    Assert ($b.Watch(600) -eq 0) 'the picture ends with the access'
    $sunshine.Admit($a.Id, $b.Id); Start-Sleep -Milliseconds 200; $sunshine.Forget()
    Assert ($b.Start() -eq 200) 'it can come back when admitted again'
    $b.Setup(); $open = $b.Dial(); Start-Sleep -Milliseconds 200; $sunshine.Admit($a.Id); Start-Sleep -Milliseconds 200; $null = $b.Announce($open)
    Assert ($b.Watch(1500) -eq 0 -and !$sunshine.Started($b.Id)) 'a conversation that began before the removal leads to nothing'
    $sunshine.Admit($a.Id, $b.Id); Start-Sleep -Milliseconds 200
    $null = $b.Start(); $b.Setup()
    Assert ($b.Announce($b.Dial()) -match ' 200 ' -and $b.SeesPicture()) 'and with access there is a picture again'
    $sunshine.Silence(); $null = $b.Watch(3700)
    Assert ($b.Watch(600) -eq 0) 'without word from the service, the picture ends after three seconds'
    $sunshine.Admit($b.Id); Start-Sleep -Milliseconds 200

    $before = $sunshine.Released
    $null = $b.Connect(); $sunshine.Admit(); Wait-For 6 { $sunshine.Released -gt $before } 'the host to report that everyone is gone'
    Assert ($b.Get('/serverinfo') -eq 401 -and ![TestPort]::Waiting($rtsp)) 'the host confirms that everyone is gone, and nobody is'

    $sunshine.Admit($b.Id); Wait-For 3 { $b.Connect().Get('/serverinfo') -eq 200 } 'to be admitted again'
    $null = $b.Connect(); $sunshine.Pause(); Start-Sleep -Milliseconds 400
    Assert ($b.Launch() -eq 401 -and $b.Connect().Launch() -in $refused) 'nobody starts a stream while the desktop is out of reach'
    $sunshine.Admit($b.Id); Wait-For 3 { $b.Connect().Get('/serverinfo') -eq 200 } 'to be admitted after a pause'
    Assert ($b.Connect().Launch() -eq 200 -and [TestPort]::Waiting($rtsp)) 'afterwards it can start again'
    $null = $b.Connect(); $sunshine.Silence(); Start-Sleep -Milliseconds 3600
    Assert ($b.Get('/serverinfo') -eq 401 -and $b.Connect().Get('/serverinfo') -in $refused -and ![TestPort]::Waiting($rtsp)) 'without word from the service, access ends after three seconds'
    Assert ($sunshine.Running) 'the host is still running after all of that'
} finally {
    foreach ($item in $viewers) { $item.Dispose() }
    for ($i = 0; $i -lt 20 -and (Test-Path $folder.FullName); $i++) { try { $folder.Delete($true) } catch { Start-Sleep -Milliseconds 250 } }
}
