# ChubbyLight architecture

The Windows household build bundles a Qt launcher, a Windows service
and separate streaming workers. The native Hive handles admission,
management, local session rules and encrypted Desktop and Remote streams.
A Windows lock or temporary desktop switch keeps established streams connected.
Each host reports the start of an authenticated video channel over an
inherited pipe. Cancel pending requests, block new streams and keep checking permissions.
If a desktop is inaccessible, send black frames, silence playback and discard input.
Recheck the same output on return. A disconnected Windows session ends sharing.
The installed service also reaches the lock screen and UAC. Hosting before the
first sign-in remains open.

## Process boundaries

The native C++ core owns identity, permissions and session lifetimes.
Keep it independent of Qt and the capture and decode loops. Platform
adapters store keys and implement local IPC. The Qt Quick window and
tray present state. Closing either must leave hosting and transfers alive.

Moonlight runs the interface and client with MSVC and Qt. Sunshine runs in
its own process built with GCC. This preserves both streaming pipelines,
avoids sharing C++ objects between compilers and lets hosting outlive the
window. As in Sunshine, the host stays ready while this PC shares. It tests the
graphics card once instead of for every viewer. For each session the service names
the screen and then the admitted viewers. An empty list ends every stream, and the
host confirms before anyone else gets a screen. The host also ends every stream
if the service dies.

Sunshine keeps its own list of paired devices on disk. We leave it empty, because it never
expires and a second list could contradict the first. Sunshine asks `may_stream` in
`host/admission.cpp` instead: for a new connection, for each request on it, for a waiting start
and for every running stream. The answer is no as soon as the service has been silent for
three seconds. `host/admission.h` also closes the requests a viewer never needs.

Pausing hosting closes the host. Hiding previews leaves streams running. Further screens get
a host of their own on first use. A change of picture settings or graphics card starts
it anew.

Sunshine repeats its test of the graphics card, which takes seconds, whenever a screen
comes or goes. A virtual display does that at every start. What a card can encode
depends only on the card and its driver, so `host/graphics.cpp` keeps a device on it.
Windows ends that device for good once the card is gone, restarted or got another driver.
While it lives, the last test still holds. With screens on several cards the test always
repeats, because it also decides between them. If a stream fails before its first picture
all the same, the viewing PC asks once more for a new host, which tests everything. Nobody has
to approve that second attempt. The sharing PC remembers for 90 seconds what it let in, and
forgets it when someone stops sharing or changes a rule.

Sunshine's keyboard, mouse and touch go through its library `libvirtualhid`. Without a driver of its own that library uses Windows' ordinary input. We
only have this way. LizardByte also sells a driver. Its files carry a license that forbids passing them on, so `scripts/Trim-Upstream.ps1`
removes them. Without them the library never uses that driver, even where it is installed. Controllers use ViGEmBus, as in Sunshine without the paid driver.

`upstream` holds the original sources of both programs. What only we have stays in our
own folders, so their updates stay easy to take over. `scripts/Trim-Upstream.ps1`
removes the folders the Windows build never reads. `client/client.pri` and `host/host.cmake`
connect our code to their build files. Moonlight is built as `features/Viewer/Viewer.dll`. The launcher, `client/Launcher.cpp`, is a
program of its own that only loads this library in the processes that show a stream. The library for the
picture a phone scans, `upstream/qrcodegen`, is there too.

The app for Android is in `phone`. It takes Moonlight for Android as it is, without a changed line: `phone/build.gradle` and
`phone/app/AndroidManifest.xml` put our name, icon and pages in place of Moonlight's from outside.

The public `ChubbyLightSetup.exe` creates a private `ChubbyLight.exe` for the
household. It holds the base and the invitation. Run it on each PC, which then chooses
its own features and who may connect to it, see "Setup and features of a PC".

## One window

The PC list, the Hive and Settings share one window. Settings has four sections.
**Client** covers streams watched on this PC, **Host** covers access to this PC
and how it sends its picture, **Features** covers what is installed, **General** covers the app.
What isn't installed has no place in the window: without Viewer there is no PC list and no Client section, and without Host the
section is called Access and only covers what other PCs may do through features. The PC list only shows PCs that share their screen.
Host replaces Sunshine's browser settings. Moonlight's own launcher and command line are
not part of the program. Settings apply to the PC running that window. The PC
list cannot change settings on another machine.

`Picker.qml` owns the shared Windows list, keyboard navigation, hover and search.
The containing row owns placement. Dismiss on release outside so the same gesture
cannot reopen the list or operate the chooser behind it. `PopupGuard.qml` covers
other chooser windows. `NumberInput.qml` clears focus on an outside press and
passes that press through to the next control. Each editor validates its own value.

The service owns the host's picture and sound choices and stores them in the
local profile. Each choice maps to fixed engine settings in
`service/host_options.cpp`. The defaults add nothing, so they match the original.
Saving a different host video or sound setting disconnects current viewers. Each screen is encoded by the graphics card it
is connected to, so there is no separate choice of card. Viewers choose
resolution, frame rate, bitrate and HDR. Hosts can withhold HDR independently
of codec choice using Sunshine's SDR-only advertisement for HEVC and AV1.

Anyone controlling a streamed desktop can operate its settings window.
ChubbyLight treats streamed input like local input. The receiving PC
must check streaming, file transfer and agent permissions separately.

## Desktop and installer UI

The desktop and installer mockups are the approved design baseline.
The custom installer evolves with the app. Creating the household file only asks who may join and who manages the Hive.
Everything about one PC is asked on that PC.
Implement each flow with small, reusable components. Keep the prototype code
and simulated data out of the product. Match layout, artwork, focus, hover and
motion across window sizes. Animate state changes by default, including entry
and exit. Only the in-app animation preference disables motion.

## Hive

LAN discovery supplies addresses only. The invitation pins the first trusted
peers. Each PC uses its own certificate for mutual TLS and signs changes.
Windows protects its local profile with DPAPI. The invitation itself is
a private file. Setup keeps new applicants separate from the active
profile. Enrollment only makes outgoing requests. The installed service
listens for incoming sessions. A returning PC replaces its old key only after the sponsor
admits the new key and local setup confirms it.

Peers automatically discover each other on the LAN. A known peer that
misses a broadcast is asked directly, so weak Wi-Fi doesn't end a stream. They replay signed
changes against the membership and rules in effect when they were made.
Removal takes precedence over stale access. An offline admission that
loses to invitation replacement cannot impose new rules. If a concurrent
replacement or removal invalidates a policy author, or two new members’
policies invalidate each other’s admission, the Hive blocks access. This conflict
requires leaving the Hive and starting over. Rejoining with
a new invitation preserves local restrictions. Conflicting administrator
rules block access until each competing policy authorizes the same choice.
If agreement is impossible, a PC can explicitly leave and start a separate
Hive with joining blocked, streaming paused and no inherited grants.

Any member PC can manage an Open Hive by default, including through a
streamed desktop. Protected adds a management password. Restricted limits
management to administrators, with an optional password. Joining and
session access have their own rules. Local stop and block stay available.
A management password unlocks a signing key locally. Peers verify the
proof against the policy in effect when the change was signed.
Invitation replacement takes effect after the new file is saved.

**Adding a device.** A PC that may change the Hive opens a door for ten minutes, for one device (`service/welcome.cpp`).
This is the only request the service answers to a stranger besides joining. The door closes with the page in the launcher.
After that everything is as if the device had been given the private file, so the joining rule of the Hive applies.

- **A PC** opens an address in its browser and downloads `ChubbyLight.exe` from there. A page with encryption would need an official
  certificate, so this one has none, and the file has no invitation in it, only the ID and name of the PC. Setup knocks there over TLS,
  at exactly that PC. Someone sees its name and the first digits of its key and lets it in. The yes belongs to the key that knocked, not to the name.
  It also answers the question of the Hive for this key, once and for ten minutes, if the PC may manage the Hive. So there is one decision. The features
  this PC has lie on the same page, and it stays until someone here closes it. Someone inside
  the home network who can change its traffic could still swap the program. The page is `ChubbyService.exe offer`, a program with
  the rights of the user that ends with the page in the launcher.
- **A phone** scans a code with the ID, an 8-digit number and the addresses. The number gets it the invitation, and five wrong ones close
  the door.

A phone is a member like a PC, with a key inside of Android's key store that can't be copied. It only calls and never listens, so
it brings its name along when it syncs. A PC does so too, for those that can't call it: a new one is often in a network that Windows treats as public.
PCs list a phone with the others wherever rights are shown. The rules of the Hive are the
same code (`core`), the rest is `phone/hive`. Android requires a sync in the last 16 seconds, including sleep,
before opening feature channels or previews. It closes expired connections before discovery and closes a PC's
channels on refusal, even if another PC still accepts the phone. It checks the current screen list and privacy
setting again when a preview arrives.
During a rules conflict it closes the channels, stops renewing streams and continues syncing so it can learn the decision.
To watch a PC it asks like another PC does. Moonlight's page then gets a key
for this one stream, and `phone/app/kotlin/chubby/phone/Stream.kt` around it keeps the PC in touch. It doesn't show Moonlight's
own error windows, which would contact a test server on the internet. Whatever is built into the app needs its license in
`phone/app/assets/licenses`, which the settings show.
Windows and Android keep the same 16:9 PC cards and positions while previews load and PCs come online.
The picture opens stream options even for one screen. Play streams or joins, and Wake is available on sleeping PCs that support it.
If the host offers virtual displays and has no monitor, Play starts one virtual display directly. A PC with a
physical monitor keeps it unless the user explicitly requests replacement in the chooser.
When joining a shared screen, Play asks for the current main display. If the last viewer has just removed it,
the viewer checks the host again and requests one virtual display only if none remain and the host offers it.
A monitor selected in the chooser is never substituted.
The action stays at the lower left on Windows and lower right on Android, opposite the PC name and status.
On Android the chooser fetches the permitted screen previews in one request and matches them by monitor ID.
Arrows switch screens there and in the compact Windows chooser when Multiple screens is installed. The Multiple screens button restores the side previews.
Android requests one screen by ID and checks the returned ID. It can also order one virtual display at the selected resolution and frame rate when the host offers it.
On Android, Settings and the stream chooser both use `StreamDefaults` and `choicesOn`.
The quick controls write the same phone defaults immediately. Back collapses them before
closing the chooser. Moonlight reads the saved resolution and frame rate and chooses the bitrate.
`OneOf` measures choice labels at the current font scale and wraps them into rows.
`CheckRow` gives a binary choice one tap target and one accessibility state.
Moonlight decides once for each stream whether a finger is the mouse or a trackpad. Our button changes the private fields it keeps that
in, by name, so check them with each new Moonlight. Its release build keeps the names.

No permanent master is required. Sync membership and invitation changes
when PCs reconnect. Each PC has its own features, access rules and hardware settings, and the Hive carries none of them.
Only a PC that may manage the Hive can approve a new one or show it a PIN. If the Hive has a password, that comes first.
The signed history doesn't prove that an administrator let a device in, so a member with a changed program could do that, too. "Administrators only"
keeps the household tidy. It is no protection from a member who attacks it. A new format of the history has to solve that. Making another copy of the invitation keeps previous copies valid.
Replacing it invalidates old invitations once a PC learns of the change.
Software updates and rollbacks require an explicit action, see "Hive updates".

A PC keeps up to 64 channels for features open, at most 24 of them for one other PC.

PCs exchange missing changes on reconnect. The history holds up to 4,096
changes. Any member can add some, so near that end only changes that manage the
Hive still count, and a member that fills it can always be removed. Before a Hive can reach that, replace the ceiling with authenticated
checkpoints retaining removed identities, invitation generations and
unresolved conflicts. Commit state atomically. Test interrupted writes,
mixed versions and peers returning with pre-checkpoint state. Unknown
policy versions must never authorize access.

The service authenticates each stream request and leases a single-use
client certificate to the host over a private pipe. The client receives
its own session key and the pinned host certificate. The workers never
receive the Hive device key. Each lease requires recent authenticated
sync. A conflict or failure to save verified changes stops access.
Retry the write before accepting new sessions.
Desktop defaults to the primary monitor. Authenticated peers with streaming
access can see monitor names and opaque IDs while the host is available.
A selected output is bound to the request and rechecked against the Windows
monitor path, adapter and output number during capture. Never substitute a
different screen. The host disables legacy pairing and leaves Windows playback
devices and NVIDIA profiles alone. The viewer follows the launcher screen unless
the user picks another. On Windows the destination monitor supplies the resolution,
frame rate and bitrate. An override for the selected remote screen takes precedence
for that value only. Resetting it restores inheritance. Both bitrate sliders use
the same steps. The selected local monitor shows its number for duplicate local names
and “(here!)” only when it shares the source name.
HDR belongs to the local monitor. Playback options apply on the viewer.
Moonlight measures the stream, `client/Statistics.cpp` decides what of it is wrong and paints it. By default a value
only appears after two bad seconds in a row, with what would be normal beside it. What is normal depends on
the frame rate and the screen. On the host a single slow picture counts as well, because a stream stutters long before the average says so. Who encodes, GPU or CPU,
comes with each renewal of a session. Pictures are compared with what the other PC sent, because a still desktop is sent less often.
Viewers can set warning limits for network latency, jitter and frame loss and choose how many consecutive seconds (1–10) trigger a warning. A manual statistics toggle takes precedence until the stream ends.
The client probes the decoder on the selected monitor and checks that
monitor again at launch and on display changes.
Desktop mode sends pointer positions, which stop at the edge of the picture. In windowed and borderless streams,
entering and leaving the picture also sends a separate message on the reliable mouse channel. A drag waits for
button release. The host omits the pointer from capture only when every viewer on that output has left the picture.
This never moves or hides the pointer on the host desktop. Even on an idle desktop, Desktop Duplication can redraw
the saved frame when pointer visibility changes.
Game only sends relative motion. In Automatic mode, with each renewal,
once a second, the other PC says whether a game has hidden and captured the pointer. The viewer then
sends movements until the game lets go. A hidden pointer alone is not enough, because text fields and
players hide it too. A game also locks it to an area. On a single screen that area can be the whole
desktop, so there a fullscreen window that takes every movement, or a pointer that returns to its
middle, counts as well. Several screens always use positions.
Until the viewer knows, the host itself makes movements of its positions, for two seconds at most, or the game would take each of them for
a wild push (`core/pointer.h`). When the game lets go, the answer says where the pointer is, and the viewer puts its own there first.
Before Windows shuts down, restarts or signs out, or ChubbyLight quits or restarts from the tray,
the launcher tells the service. The capture worker signals a clean end over the stream itself,
just as it does when the host stops sharing or pauses hosting.
The viewer also remembers a shutdown reply on renewal or close, so it can skip the reconnect prompt
even if the other channel goes away first.
For a reciprocal stream, the service checks the shared output and the remote reflection
flag. The viewer checks that its window actually lands on that output. For a single
marked window, the launcher checks the session again after 1.8 seconds and ends only
the new connection. `Singularity.cpp` animates a local frame only when the foreground
viewer fits on one screen. Failure to capture skips the effect.

A lost renewal can retry once on the same lease. After a connection drops,
only the user can start a new session with the same device and monitor.

Each host sets a default for new streams and can override it per PC.
Instant, approval, one-time PIN, password and block are independent of
membership. A prompt belongs to one authenticated PC and one session
certificate. A stopped attempt cannot restart by polling. Passwords
travel over mutual TLS and only salted verifiers persist on the host.

The launcher requests a single preview per PC and fresh monitor previews
when its chooser opens. A setting repeats this while its window is visible.
The card of this PC shows its own main screen. The launcher takes that picture just before its window opens, so it doesn't
show itself, and never hides the window from captures, which others would see blink.
As a stream opens it asks once for a large picture of that monitor. Only authenticated
peers with instant access can receive any of them. Hosts can hide previews or
reduce them to at most 16 pixels per side before transmission, including when a stream opens.
The viewer's own blur is a separate local display setting. Keep images in memory and clear them when access, layout
or visibility changes. The picture a stream opened from may outlast a layout
change until the stream has closed. Losing access removes it at once.

That picture grows from its tile over the monitor a fullscreen stream will
cover, or inside the launcher for a windowed one. It becomes sharp as the stream
gets closer. The service reports each step, and the launcher says it in one line.
A viewer stays invisible to
the user until its first rendered frame, then appears at once and ends the
transition. The service tells the launcher when a picture appears or closes.
The bar with the shortcut, a tip and the current step has a window of its own in front of everything. So the stream
appears below it, and it fades away over the stream, first around the pointer. Meanwhile it lets every click through.
If someone turns to another program while a stream opens, the bar goes behind that one.
A closing viewer holds its last frame for up to 300 ms while the launcher takes that picture
from the screen and places it behind it. The return follows the current monitor geometry as Windows restores
the desktop. The fullscreen return layer lets clicks through. A closing session cannot be resumed, and a new
stream to the same PC waits for the old one to finish. The picture shrinks into its tile and stays there until the
next preview. Only capture this frame with instant access and unblurred previews.
Otherwise the launcher uses artwork for the return animation. If the other PC
ended the stream, its last frame is gone at once and the preview returns instead. The launcher identifies each
viewer by both the session's worker process and its marked video window. Tray Restart and Quit wait for the
picture to return to its tile before the launcher exits. A minimized viewer uses the tile artwork.

In Settings → Client, pins beside playback, input and display options choose which rows appear in the
stream dialog. Pins apply to all PCs and do not change values. The dialog saves changes to window mode,
shortcut routing, the close action, playback and combined screens for that PC on launch. Cancelling
discards those edits. Virtual display availability still depends on the feature and the selected PC.
The menu beside Stream offers Windowed, Borderless and Fullscreen. Borderless fills the current desktop. Fullscreen requests
Moonlight's exclusive mode, which can change the display mode. Combined streams offer Windowed and Borderless.
When multiple screens are selected, the viewer can combine them in one window or assign each to a local monitor.
A single local monitor automatically uses one window. The launcher leaves Windows desktop selection to the user.
The app's animation setting is independent of Windows.
Reopening it leaves streams running. One launch can be pending while other
PCs play. Each connection has one lease and one local session ID.
Tiles and tray actions use this ID so a stale click cannot stop a reconnect.
Keyboard and controller input follow focus. Multiple controllers and the
hold-Start mouse shortcut use Moonlight’s own settings, both on by default. Absolute mouse movement can
cross windows of the same foreground connection. Stop sharing ends incoming sessions.
Disconnect all and the emergency shortcut stop both directions. If the stream in front shows a PC
that itself has a stream in front, the shortcut closes that one first: the service asks the other PC
once and stops everything if it hears no yes within 700 ms. Only a PC that is watching may ask.
Pressed again within two seconds, the shortcut stops everything without asking, so no other PC can block it. On exit
the service stops listening before waiting for the viewer or network.
A per-user job owns each streaming worker. The launcher starts the service over
inherited pipes and stays in the tray when its window closes. Closing or
minimizing the launcher cancels pending connections. Minimizing a live stream keeps it running.
Closing the viewer disconnects by default. With Keep streaming, a user close minimizes every window
of that session and opens the launcher. Resume on its PC tile restores those same windows. Explicit
disconnects, service stops and the emergency shortcut still end the stream.
Windows sign-in can start the launcher in the tray for the current user.
The installation allows our programs in the Windows firewall, so Windows never asks about them.
System shortcuts stay local unless the viewer sends them to the other PC.
Local settings remain available offline. An indefinite pause, the hosting timer
and preview privacy are independent. A rollback to a version without preview
privacy starts with hosting paused if previews were hidden or blurred.
Timed pauses survive relaunch. A pause until restart ends
only after a newer Windows boot record. If that record is unavailable at
setup, the launcher reports that hosting will stay paused until the user resumes it.
If a pause cannot be saved, sharing stops immediately. The service retries
even offline and leaves a marker for restart when the directory is writable.
A pending Hive removal is saved with the pause.
A change of LAN address, adapter or subnet stops existing sessions and
starts discovery again.
Peers must synchronize before starting another stream.

## Shared sessions

The window that Windows has in front
selects the input target. Losing the front releases held keys, mouse buttons
and touches and returns gamepads to neutral. If a host had to be killed, the service releases what it still held. Only the final incoming
viewer releases the host layout.

The host checks each viewer independently. Each may choose any active screen, including individual virtual displays.
The first viewer decides whether to replace the physical screens. Joining does not change that layout. The host starts a
worker for a newly requested monitor without moving any active capture to a different port. The layout returns after the last
viewer leaves or the host crashes. Moonlight allows one active session
per process, so several screens use a client each. Each screen on the host
has a worker, fixed port range and certificate, and its own folder in `host/config`.
Renew only the subscribed viewers on each worker. Closing a window or
losing an output ends the group. Other connections stay independent.

Track held keys and buttons per viewer. In Desktop and Remote, release a
control when its last holder lets go or leaves. All viewers share the one
mouse and keyboard, and each has controllers of their own.

When a PC has a stream from another PC in front, its tile offers the way straight
to that one. Play still opens the PC itself, as a stream inside a stream. Each viewer can map a subset
of the active screens to local monitors without changing the host layout.
Joining an existing virtual session as a player leaves the displays alone.

**A busy graphics card.** Measured in December 2026 with an artificial load on an older card (GTX 1070 Ti), 1080p at 60 frames a second, and
an invisible viewer that counts what arrives:

| Work on the card comes in pieces of | Frames a second | Time for a frame, usual and 1 of 100 | With the processor as encoder |
|---|---|---|---|
| nothing | 60 | 7 and 9 ms | 59, 17 and 45 ms |
| 7 ms, like a game | 60 | 5 and 9 ms | |
| 16 ms, like a heavy game | 59 | 8 and 22 ms | |
| 38 ms, like a render | 39 to 55 | 11 to 25 and 29 to 37 ms | 39, 37 and 52 ms |
| 110 ms | 5 to 12 | 50 to 90 and 160 ms | 29 |

What waits there is the picture before the encoder, because the card finishes a piece of work first. The host already has the highest
priority on the card. The same measured on a PC with a new card (RTX 5080), a second graphics chip in its processor (Ryzen 9 9950X3D) and
the parts of a render one by one:

| Load | Encoder of the busy card | Processor as encoder | Virtual screen on the second chip |
|---|---|---|---|
| nothing | 58 FPS, 2 and 7 ms | | 57 FPS, 5 and 6 ms |
| computing (OpenCL), pieces of 5 and 40 ms | 59 FPS, 3 and 4 ms | | |
| all processor cores | 59 FPS, 3 and 6 ms | | |
| one video on the card's encoder | 60 FPS, 8 and 31 ms, uneven | | |
| three videos on the card's encoder | 22 FPS, 56 and 65 ms | 60 FPS, 8 and 10 ms | 57 FPS, 5 and 6 ms |
| the same with all cores | 37 FPS, 34 and 64 ms | 60 FPS, 10 and 14 ms | 58 FPS, 6 and 7 ms |
| drawing, pieces of 38 ms | 45 FPS, 16 and 41 ms | 49 FPS, 18 and 35 ms | 58 FPS, 5 and 9 ms |
| **one real render in Vegas**, encoder half busy | 53 FPS, 11 and 39 ms | 60 FPS, 7 and 11 ms | |
| **two real renders**, encoder three quarters busy | 57 FPS, 18 and 39 ms, uneven | 58 FPS, 8 and 10 ms | |

So a render that uses the card's encoder takes it from the stream. Then **the processor encodes**, and the card again once it's free.
This is off until someone turns on "Stay smooth during renders" on the PC that is watched. The numbers below are the usual ones, others can be chosen there:

- **When** is decided in `core/encoder_choice.cpp`: another program uses at least 30 % of our card's encoder, and at least 5 % of the pictures take longer
  than 15 ms, for five seconds. Back after 10 seconds without that. Lag alone never does it. A game doesn't use the encoder and needs the processor itself,
  so nothing changes while something is in fullscreen, even if the game is recorded. If the processor is no better than the card was, the card gets the
  stream back until that render is over.
- **Who uses the encoder** is asked in `host/encoder.cpp` from the counters behind Windows' task manager, and only while pictures are late. The names of the
  encoders are known for NVIDIA and AMD. Intel wasn't tried.
- **The change itself** happens where Sunshine starts its capture anew anyway, such as after a change of screens. The stream goes on with a whole picture
  after 0.2 to 0.8 seconds. The viewers hear of it a second before, through the service, and say so in Moonlight's own message at the bottom left.
- The processor can take over H.264 and HEVC. AV1, HDR and 4:4:4 stay on the card. For HEVC it works on one picture at a time with small blocks and the
  fastest preset: with Sunshine's settings each picture would wait for the next one.

With three videos on the card's encoder, HEVC and the change in the middle: 57 ms for a picture before, 9 to 11 after, and 13 with all cores busy as well.
Every picture could be decoded.

Letting the render go last on the card only brought 22 to 37 FPS. A virtual screen that Windows draws on the second chip stays smooth under everything, but
windows have to move there. SudoVDA takes the wanted chip (control code 0x802). That isn't built. The name beside the pointer (Shared control) turned black
in the stream once, after such a screen on the second chip had come and gone.

The launcher is one window. `client/ui/Home.qml` holds what it knows and decides, and puts the parts together.
Each page and each kind of button is a file of its own beside it. A part gets `root`, the window, and says
which other parts it needs. `Look.qml` holds what all of them share. `client/Home.cpp` hands the
service's status over by name, so a value has the same name on both sides.

## Windows service

As in Sunshine, a Windows service gives the host the rights of Windows itself.
Without them Windows drops input to administrator windows and hides UAC and the
lock screen. The service follows `upstream/sunshine/tools/sunshinesvc.cpp`.

One `ChubbyLight.exe` installs for the whole PC after one permission prompt. It
unpacks to `Program Files\ChubbyLight\current`, where only administrators can
change files, registers the service, allows both programs on private local
networks and adds an entry to Windows' app list. An update ends the launcher and all streams, keeps one `previous`
folder and waits until the service of the new version listens to the launcher. If that doesn't happen, the version before
comes back. `device/settle` marks a version that never got as far as its first start. If the power fails before that, the next installation keeps the last one
that worked. A PC that lost its program in the middle of an update gets it back by opening the file again. Never run these rights from a folder the user can write to. The host's key
folder is closed to other users.

The identity belongs to the PC, not to a Windows user. It lies in `Program Files\ChubbyLight\device`
together with the rules of this PC, encrypted for Windows itself and closed to everyone else. It stays
there across updates and even after an uninstallation, or the PC would be a stranger to its Hive. The
settings of the launcher stay with the Windows user in `%LOCALAPPDATA%\ChubbyLight`. Setup still creates the
identity there, with the user's rights. The installation writes down who that is. The service takes it over as soon as that user is at the PC, and
no copy stays behind that their programs could read. The same happens with PCs from before this change.
The service never makes an identity up.

Only the Windows user whose identity it was controls the PC. The file `owner` beside the identity names
them. Updating keeps it, and removing ChubbyLight forgets it, so whoever installs it again takes over.
While another Windows user is at the PC, it shares nothing, so nobody shows the desktop of somebody else.

The launcher keeps normal rights. The `ChubbyService.exe` it starts asks Windows to
start the service and forwards messages through a local pipe. The pipe refuses other PCs and
admits only that user. Its name lies where only administrators and Windows can create one, and the launcher's side
still checks that it belongs to Windows. Like Sunshine's service, ours starts one worker with system rights in
whatever session is at the PC's screen, and a new one if that changes or the worker crashes. The worker runs
the Hive and the hosts. It opens files of the user only as that user and starts viewers only with the user's
normal rights, because they decode data from other PCs. Viewers open in the session of the launcher. That can
also be one of Windows Remote Desktop, while other PCs still see the PC's own screen.

"Start with Windows" sets how Windows starts the service, and nothing else remembers it. With it, the PC
is reachable before anyone signs in, after a sign-out and if the launcher crashes. Without it, the service
shares nothing before the launcher is there and ends with it. "Quit" always ends it, until the launcher or
Windows starts again. Without a launcher nobody could answer, so approval and one-time PIN are refused then.

An installed copy never works without its service, because administrator windows and
the lock screen would fail without a word. Only a build under test works with the user's rights.

Programs with more rights than the user load nothing from folders the user can write to.
OpenSSL ignores its settings file. The installer carries its own manifest and takes
libraries from System32 only. Removal runs from the protected folder.

The public installer makes the private file of a new Hive. On a PC that has ChubbyLight, or had it, it goes on to the features instead.
That is also the way to a newer version and the repair. It never brings an older version than the one that is there.
The PC keeps its Hive, and the others can follow through My Hive.

A feature that changed something for the user and couldn't put it back leaves an entry in Windows' `RunOnce`, for the next sign-in. The removal
carries out such entries right away with a copy, because the program itself is gone by then.

While Windows is locked or waits for a sign-in, established streams continue and the lock screen can be
controlled. New streams start if the rule is instant or a password. Approval and
one-time PIN need someone at the PC. Previews never show a locked PC.

## Networks

As Sunshine does, the service and the picture host listen everywhere, and Windows picks the way to another PC. Networks may come and
go, such as a hotspot, without anything having to follow. `core/network.cpp` is the only place that knows about networks. It answers
two questions:

- **Where is this PC?** In every network with private addresses, by cable or Wi-Fi. A search asks everyone in each of them. Any device
  can claim to be a PC of the Hive, so every answer is tried until a connection proves who it is.
- **Who may knock?** PCs in a network that is marked as private in Windows, or in one this PC offers itself, such as a hotspot. Windows
  has no mark for that one. In a cafe nobody may, and the service and the picture host hang up before they say anything. The ports for
  picture, sound and input only exist while someone who got in is watching, and as in Sunshine they need the secrets of that stream.

A search ends at a hotspot, but the PC that offers it sees both sides. So with each exchange PCs of the Hive also say who else they see and
where. That is only a hint: it has to be an address inside of a house, and the connection proves who is there. What a PC was
told goes no further. PCs behind a hotspot reach the whole house this way. The other way round only the PC that offers the
hotspot reaches them, because Windows hides them from the rest.

**From outside only Tailscale leads in.** Its network card counts as one more network, recognized by the ID it has on every PC, because internet
providers use the same addresses. Nobody can be searched for there. So with each exchange a PC says its address in Tailscale, and the others keep it.
A PC or a phone that has Tailscale itself uses it when it doesn't find the other one at home. The code and the page for a new PC
only name addresses at home, and the page only opens there. There is no switch for this: without Tailscale, or while it is
off, there is no way in.

**A sleeping PC can be woken** with the numbers of its network cards, which it also says with each exchange. It is the call Moonlight sends, too. A card only
hears it in its own network, so every PC that is awake calls along, also for a phone outside. Whether the PC wakes is up to its BIOS and
Windows, and nobody can ask that, so a tile says "Waking…" until the PC is there, for a minute at most.

Windows marks many new networks as public, and then nobody gets in. The launcher says so and opens Windows' own settings. It never changes the mark itself.

Who gets in is up to the keys of the Hive. The firewall rules are Sunshine's, limited to PCs in the same network. Tailscale adds its own rule for
its card.

## Optional features

Everything is built once. The base is ChubbyLight with nothing ticked in Setup: the identity, the Hive, the network, the window, updates and
repair. An optional feature is a file in the folder `features` of the installation, a folder with its name there, or both, and all of its code
is in there. Setup copies the files of the ticked features and never builds anything.
A new feature is a new folder in `features`. Its `feature.json` has its name, a bit of its own in every
selection, and the line Setup shows for it. `needs` names features of which it needs at least one, `recommended` ticks it in the short way
through Setup. The build, the packages, Setup and the tests take everything from there, and
nothing else has to know the feature. A bit is never used again for something else, because installed PCs and
invitations remember it. Phones learn about a host's available screen provider through sync.

**Host and Viewer** are features, too, because a PC can be there for messages alone. They are the only two the base knows by name, as it runs the streams.
Without Host the service refuses everything that would show or control this PC. Without Viewer it starts no stream.

The base never asks whether another feature is installed. It has general places that it also
uses itself, or that stay empty:

- **Screens.** "Which screens do I send?" A session names the main screen, monitors, or
  orders like `{"feature":"Remote","width":…}`. The service gives an order to the feature's
   program only if the signed file declares `SCREENS`. The program returns screens to the service.
- **Program.** A feature that must act on its own runs as a program that the service starts
  with a request on its input, one line of JSON each way, see `service/features.h` and
  `features/remote/Remote.cpp`. If such a program ended badly, the service starts it once more without any
  order, so it can take away what it left.
  It only gets system rights if it can't work without them.
- **Place.** "Where does a picture live on this PC?" Moonlight asks in every stream, and the viewer
  itself answers for an ordinary window. A feature may answer instead with a library that the
  viewers load, see `client/Place.h`. The request names the feature and carries its wishes, which only
  that library reads.
- **Page.** The file carries its part of the launcher as the resource `PAGE`: what it offers and
  what it says, as QML. The launcher draws it in its own style. The list of what a page
  can contain is in `client/ui/Home.qml`.
- **Door.** "How does a feature talk to itself on another PC?" Its program asks the service on its own PC for a
  channel, through a local pipe that only the user of this PC can open. The service there checks the PC's key, the
  installed feature and the permission, starts the feature's program for exactly this PC, and then both services
  only pass bytes on, see `service/channels.h`. They never look at what is said. This part stays in
  the base. With no such feature installed, no pipe exists and every request is refused.
- **Companion.** "What else goes along with a stream?" A feature whose file has the resource `COMPANION` accompanies
  streams on both sides. The service of the PC that watches runs its program for the user there and tells it which streams
  are on the screen. It ends by itself. The watched PC opens the door to such a feature only for a PC that watches it, or did in
  the last ten minutes, and tells its program when the stream has ended. A program that still works on something may finish.
  This is as visible as the stream, so it needs no permission, but the user of either PC can take it away for the other
  one. Pausing hosting or blocking a PC ends the companion with the stream.
- **Display.** "Who is watching this PC?" The service runs a feature whose file has the resource `WATCHED` for the user at this PC while
  someone watches, and tells it who that is, which of its real screens they see, who last moved the mouse, and whether they still do. The
  host reports that, because only it knows which viewer an input came from.
- **Install.** "Who may bring a new version?" The service has the rights for it and checks the file. It only takes one from a feature
  whose file has the resource `INSTALLS`.
- **Refusal.** A PC that can't fulfil an order refuses it like any other connection, names
  the feature and the reason, and the page of the viewing PC explains it.

What touches picture, sound or input must run inside the host or viewer and must not copy the
picture once more.

`Runner.exe` holds the signed list of all files. When the service starts it first locks the
files in `features`, then lets `Runner.exe` check exactly those that were ticked. A file that is
missing, changed or linked stays unused. ChubbyLight runs without that feature and says so. This
doesn't protect against someone who already has administrator rights.

### Setup and features of a PC

The private file proves that a PC may join, and nothing else. It is the base and the invitation. What a PC gets is chosen there, from
`features.json`, the same list in Setup and in Settings. `client/ui/Catalog.qml` holds the rules of the choice for both.

- **One way in.** Setup shows what will be there and who can connect before anything happens. "Use recommended settings" needs one more click,
  "Customize" asks for features and access. Settings → Features only prepares a change and opens the same Setup for it, as a copy of the
  installed version. So there is one place that installs.
- **Where features come from.** `client/Components.cpp` asks one source after the other and only for what is still missing: what lies on this PC, files
  with features beside the program, the PC that adds this one, our releases on GitHub, and a file someone picks. `ChubbyLightSetup.exe` has
  everything and serves as such a file. Settings can save what a PC has as one, without an invitation. A download begins with the end of
  the file, where the list is, and then takes only the ranges of the missing features. Nothing about the Hive is part of a request.
- **What decides.** Only `Runner.exe` puts parts together, each checked against the signed list. They have to be of one version. That is the
  one of the program that asks, or a newer one that has everything. A PC never gets an older one.
- **Installing with administrator rights.** The installed `Runner.exe`, which only administrators can change, checks the next file, copies it
  into the protected folder and starts it there. The first installation has no such program yet, so Windows asks about the file itself.
- **A smaller change.** With other features of the same version, `previous` stays the version before. Whatever was left out is deleted there, too.
  What another program still holds open goes with the next change.
- **Local authority.** A fresh PC asks before each connection until someone there chooses otherwise. No invitation, administrator or update can change that from
  elsewhere. When the service starts without a feature it takes back what others could do with it. If Host is gone, open rules return to
  asking. Whoever was blocked stays blocked. A feature that comes back begins without permissions, and so does a PC from which ChubbyLight was removed.
- **Without a network** a PC can install everything that lies there and joins later by itself. Setup tells apart whether the internet or a PC of the Hive is missing.

**Multiple screens** is `features/Multiple screens.dll`. On its own, a PC requests one screen at a time
and a host accepts a request for several only if it names an installed feature that displays them. The
library runs in the viewers with the user's rights. The first viewer plays the sound for all of them
and owns the window if the screens share one. Only viewers of the same request may join it. A drag stays
on the connection where it began and sends positions beyond its own picture, where the other screens
lie on the desktop of the other PC. A negative picture size marks them, which Moonlight itself never sends. Any other
position still stops at the edge. The other PC says with each renewal where its screens are. A viewer can
move the pointer to any screen of the other PC anyway, as movements were never limited to one.

**Remote** is `features/Remote.exe`. It needs system rights, because Windows lets no ordinary
program switch screens while the PC is locked or shows an administrator prompt. It uses an
existing SudoVDA adapter. No driver is bundled. One program keeps all displays of a session and answers
with the new screens. Each capture checks the target, adapter and Windows name. The program also checks
that its displays keep their places, and beside the real screens that nothing about those changes.
Additional virtual displays sit to the right of the existing screens.
Joining by screen ID uses the existing targets without changing displays.

Windows remembers the user's arrangement for each set of connected monitors: places, sizes, refresh rates,
rotation and HDR. We never save ours there. So when the virtual displays disappear, Windows returns to the
user's own arrangement by itself, also when the program is killed, because the driver removes displays that
nobody asks for any more. That took one second after a session and two to three after a crash. We keep no copy.
It could be older than what the user wants, and it would need a repair of its own when a monitor is gone.
Sunshine's own monitor code isn't used either. It saves a copy, handles one display and returns to it when
its host starts again.

**AI agents** is `features/AI agents.exe`, the same program on both sides. On the agent's PC, Claude Code
or Codex starts it and gets its tools over the Model Context Protocol. On the other PC the service starts it
as a guest: with the normal rights of the user at that PC's screen, in a job that ends with it.

- **Registration.** On first launch with AI agents installed, the launcher asks the feature to register its local MCP server
  for the Windows user's existing Codex and Claude Code installations. It leaves existing entries and incoming permissions alone.
  Set up in Host settings is available for agents installed later. A running agent may need a restart to discover the tools.
- **Permission.** Each feature that lets another PC do more than watch has a permission of its own for each PC. It is
  off until the user at that PC gives it. Streaming rules, preview privacy and hosting pauses don't change it. A person who
  controls the agent's PC can use what that PC may do. If another Windows user takes the PC over, all permissions are gone.
- **Stop.** Taking the permission away, removing the PC from the Hive or "Stop agents" ends the guest and everything it
  started at once, even if the guest hangs. A stop lasts until someone at that PC allows agents again. Programs that an
  agent opened for the user stay, because the user's own Explorer starts them.
  Stop is made for agents that do something wrong, not for attackers. A program made to get away can, for example through a
  scheduled task, and then has all rights of the user, even to allow agents again. Only allow PCs you trust.
- **Diary.** The guest tells what it wants to do and waits until the service has written it down in `activity.log`
  beside the identity, where only Windows and administrators can change it. What an agent types with the keyboard or into a running task isn't in there,
  only how much, because it can be a password. What can't be written down doesn't happen. At 20 MB the file is put aside and
  the one before goes, and nobody can write more than 2 MB an hour, so older entries stay for ten hours at least.
- **Trust.** The service takes nothing from the guest but short lines in a fixed form, and never waits for it. The
  other PC isn't trusted either: when an agent fetches files, only what it asked for arrives, and never through a link.
- **Limits.** Nobody signed in means no agents. A locked screen or an administrator window can't be seen or controlled, but
  commands and files work. An agent gets administrator rights only the way the user would.
- **Long work.** Each tool call is a connection of its own. Running commands belong to the guest, not to the connection, so
  they survive a break of the network. The guest leaves after ten idle minutes.
- **Files.** `features/shared` copies files and folders of any size and continues where a copy broke off. A file only gets its name
  once it is complete. The receiver refuses names that lead out of its folder. Copy and paste will use the same code.
- **Updates.** An agent may keep its tool open for days. The installer moves the running program aside, so it keeps
  working, and the next update deletes it.

**Shared control** uses `features/Shared control.exe` on the watched PC. Windows excludes the frame and labels from capture
(`WDA_EXCLUDEFROMCAPTURE`). Set and verify this protection before showing the window. Some Windows systems require setting it
before enabling the layered style. The host helper uses raw input device headers to distinguish physical mouse and keyboard activity
from injected input. It reports the device class only. The host links remote input to the authenticated session.
An authenticated activity feed lets each viewer draw labels locally, omitting its own activity. Pointer and keyboard
owners expire independently. Movement shows a name by the pointer. During physical screen sharing the host shows
typing at the bottom right of its main desktop, independent of the cursor. Viewers use the bottom right of the
stream window. The feed carries no typed text or key codes.

**Copy and paste** is `features/Copy and paste.exe`, the same program on both sides, a companion here and a guest there. One
conversation over the door serves both directions.

- **When.** The clipboard follows the user. Going into a stream takes the last copy along. What is copied over there comes back at
  once while the user is in the picture, and up to five seconds after they left. Nothing leaves a PC because a stream is
  merely open. Moonlight types the clipboard with Ctrl+Alt+Shift+V, which still works.
- **What.** Each Windows user can limit both directions to plain text or to text and pictures. Only the latter and “Everything” include HTML and RTF, which can contain images. The feature reads the choice from the user's registry, including when serving a previous file offer. Text, formatted text and pictures go at once, up to 128 MB. A copy that can't be delivered is tried again. The marks that keep passwords out of the clipboard history go
  with them.
- **Files** only travel when someone pastes them. The clipboard offers them as files without a folder (`CFSTR_FILECONTENTS`), so
  Explorer copies them with its own progress window, and nothing lies in a temporary folder. A read waits up to a minute for
  a broken connection to come back and goes on at the same place, unless the file has changed. Programs that only take
  files from a folder can't paste them. Explorer's way knows no names longer than 259 characters. A message names everything
  that couldn't be copied. The files have a thread of their own that keeps answering Windows while it waits for the network, or
  every program that copies something would have to wait with it.
- **After the stream** its files can be pasted for ten more minutes. The watched PC gives nothing else by then. If a password
  manager clears a password that went over, it is cleared there too, also in these ten minutes.
- **In a circle.** Each copy has an ID that begins with the PC it came from. No PC gets its own copy back, and none
  gets the same one twice. A PC in the middle passes on text and files in both directions.
- **Trust.** The other PC can be taken over. Only the PC where the user sits says where they are, so nobody can push something
  into a clipboard uninvited. A PC asks for files by their number, never by a path, and only for those that were copied for it.
  Everything it sends has a limit, and nothing waits for it for more than a few minutes. Names are checked before
  Explorer sees them, because it would follow them out of the folder, and nothing arrives hidden. Still, whoever pastes files takes what
  that PC gives: Windows doesn't tell where they are pasted, so they also go into an existing folder with the same name, or through a
  link that has this name.
- **A phone** speaks to the same guest, see `phone/hive/src/main/kotlin/chubby/hive/Clipboard.kt`. It takes texts and pictures along. Files stay on the
  PC, and a formatted text arrives plain. Android only shows the clipboard to the app in front, so after the stream the phone can't tell any more
  whether a password was cleared. That's why one that came from the phone is cleared on the PC when the stream ends. The button on
  the phone presses Ctrl+V, because its keyboard can't.

**Microphone** is `features/Microphone.exe`, the same program on both sides, a companion here and a guest there.

- **The other end is a driver.** Only a driver can add a microphone to Windows. The feature uses the one that Steam brings or
  VB-CABLE: what goes into its speaker side comes out as a microphone. Steam only sets its driver up when it needs it, so the
  page can do that, after Windows' own question. Steam passes samples between endpoints without converting them.
  Setup matches its microphone format to its speaker while idle. An existing mismatch can be fixed from the same page.
  This leaves physical devices and VB-CABLE alone. We ship no driver. One of our own would need Microsoft's signature.
- **Only while someone listens.** The watched PC looks a few times a second whether a program records from that microphone. Only then it
  asks for the voice, and only then the user's own microphone is on. Windows shows that as usual. The other PC can be taken over
  and ask at any time during a stream, so this protects from carelessness, not from an attacker. Each PC can be left out.
- **Now rather than everything.** The voice goes over the door as it is, 16 bits and 48 kHz, 0.8 Mbit/s. A store of 30 ms evens out
  the network. What comes later than 150 ms is left out, so a break never leaves a delay behind.
- **Loudness.** Windows can make such a microphone many times louder. The feature takes exactly that off again and changes no setting.
- **By itself.** While someone with a microphone watches, it is the one Windows uses by default, so nobody has to choose it. Not while a
  program records from the PC's own one, because someone there may be talking, unless nobody has touched the PC's own mouse and
  keyboard for five minutes. And not again after the user has chosen by hand. The
  user's own choice is written down first and put back after the stream. If the program was killed, the page in the
  launcher, the next stream or the next sign-in does that.
- **Several people** each have a program of their own on the watched PC, and Windows mixes them.
- **No circle.** The voice from another PC is never taken as the user's own microphone and passed on.
- **Local audio choices.** The chooser and Client settings share a playback device for new streams and a voice source across streams.
  The viewer passes the chosen SDL device name when opening stream audio. It leaves Windows playback defaults alone.
  The microphone feature keeps the user's capture and virtual input endpoint IDs separately. Off and an unavailable explicit source
  both stay silent. The recovery note includes the virtual input used for that session so changing the next route cannot prevent restoration.
- **A phone** speaks to the same guest in the same way, see `phone/hive/src/main/kotlin/chubby/hive/Microphone.kt`. It has a button for it, which is
  off at the beginning of every stream, because a phone is also used where others talk. Android takes out what comes from its speaker.

**Messenger** is `features/Messenger.exe`. The launcher runs it for everything the user does on its page, and the service runs it as a guest for
each PC that brings something.

- **Receiving on Windows.** The service combines the PC limit and device permission. Both must allow a delivery.
  The Messenger guest gets the allowed types from the local service at startup (1 for text, 2 for files, 3 for both).
  Changing a limit ends affected guests and their open channels. Off and blocked devices cannot open a channel, including
  one for a phone to fetch queued messages. Photos, voice notes, folders and File Explorer sends use the file permission.
  A refused item gets a separate blocked reply before transfer. The sender can continue with the next item.
  Clipboard sharing has separate permissions and runs during streams.
- **The page** is a place of its own in the sidebar, which any feature can have. Its PCs unfold below that place, whoever wrote something new
  on top. Message text stays plain. Each group from one sender has one time and, when outgoing, the last message's receipt.
  Single photos retain their aspect ratio and show the filename underneath, shortened in the middle. A multi-file send
  can carry an optional batch ID. Each side lays out consecutive completed photos in groups of up to five with
  `core/album.h`. The viewer opens the full photo. Transfers, retries and receipts remain per file.
  On Windows the folder button selects the saved item in Explorer. Android opens Downloads for received files.
  Folders and documents use compact rows. Windows stores the file size and folder flag on send and arrival.
  In an empty chat composer the microphone starts a local recording. Send queues it as an ordinary file.
  Windows runs a Messenger child with a private pipe. It reports a peak every 50 ms, holds mono PCM in memory
  for up to 15 minutes, and writes a WAV only on Send. Closing the pipe cancels. Android records AAC in a
  private draft and moves it under the app's notes directory on Send. Leaving the conversation cancels
  recording. Neither recorder uses the streaming microphone channel.
  Chat plays local audio and video on request. Windows uses Qt Multimedia with the Windows backend, Android uses
  VideoView for video and MediaPlayer for audio. Media Foundation and MediaCodec measure local peaks for seeking
  before playback. Tracks over 15 minutes or without usable peaks use a plain seek bar. The Windows notification can ask Messenger for a local video thumbnail. Clicking it opens the chat
  and plays the file. Previews never play sound on arrival.
  Android voice notes cycle through 1×, 1.5× and 2×. Changing speed before playback
  stores the choice until the player is prepared. The conversation list, unread badges
  and tab share counts derived from the same message snapshot.
  Opening a conversation on Windows or Android can fetch YouTube titles, channels and thumbnails directly from YouTube over HTTPS.
  Only the video ID is used for those requests. Opening the original link preserves its timestamp.
  Other websites need a tap on Preview unless the user enables automatic previews on this device (off by default).
  Windows and Android use `core/web_card.cpp` for address checks and static Open Graph, Twitter Card and HTML metadata.
  Each lookup goes directly to the page and optional image host, which can see the device's public IP. Both transports
  pin public IPv4 destinations, require HTTPS on port 443, skip redirects and cookies, and bound the page and image reads.
  Cards show the original domain. If no content is usable the original link remains clickable. No preview data travels through the Hive.
- **File Explorer.** When enabled, the launcher registers a per-user submenu with one entry per device. A green
  dot shows which devices are online. The local pipe accepts selections only from the same user, session and
  installation. Selecting a device queues the paths directly for that member, including when offline. Messenger
  groups paths by device and checks membership again before queueing. The chat shows file percentages or folder
  bytes while sending. Only live transfers have progress counters, shared locally with the launcher through
  Messenger's `--show` response. No progress data is added to the network protocol or the stored conversation.
- **Notifications.** Classic, Modern and Windows XP share the same message and file groups. General settings control
  the local default style and mute state. A conversation can inherit or override them. Muting leaves delivery and
  unread status intact. The reply window shows one conversation at a time. Its gear opens the chat and highlights
  the notification control. New messages resize the popup and restart its timeout, including during fade-out.
  Screen sharing and agent activity use a separate window that stays visible when Messenger is muted.
  It uses the global style on its own. Beside a chat it follows the chat's width, position and style
  without taking focus or moving the reply field. A single sharing alert can stop the sole current viewer.
- **Who may write?** Every PC of the Hive, until the user here takes it away for one or for all. The file says so with the resource `EVERYONE`. A
  blocked PC can't write either. The service says who is writing, because it has checked the key of that PC.
- **A message waits** on the PC it was written on until the other one has it, and then goes with everything else in order. If the answer
  got lost, it is offered again and recognised by its ID. The launcher tries every ten seconds while the other PC is on, so nothing goes while it is closed.
- **Read receipts.** Opening a conversation or answering a bubble marks the incoming IDs shown there as read. Peers advertise support
  per message. PCs deliver receipts on the Messenger channel and phones exchange them during fetch. Unacknowledged receipts retry by ID.
  The last message in a group shows one check while queued, two on delivery and two blue checks on confirmed read. Errors stay visible.
- **Files** arrive in a folder of their own and only then move to the desktop, under a free name. A copy that broke off goes on, and a folder
  arrives as it is by then. Nothing is ever opened or replaced. Each file is marked as coming from elsewhere, so Windows asks before it runs a program
  and Office keeps macros out. 5 GB of the drive stay free, however many send at once. What can't arrive holds up nothing else.
- **A phone** writes in the same way. Nobody can call it, so as long as its app is open it keeps a line to every PC that is on and asks for what waits there
  (`fetch`). The PC answers as soon as there is something, or after 20 seconds without. The phone names the last text it got with its next question, and only
  then that one counts as sent. Files go both ways as between PCs. What arrives on the phone lies in its Downloads, once all of it is there. What it
  sends it doesn't copy, it only keeps Android's permission to read it. During a stream the flamingo shows the same bubble, one PC at a time.
- **What stays.** The last 200 messages with each PC and whatever still waits, in the user's own folder on each side. The log of a PC says who sent something and the names of files, not what was written.

**Hive updates** is `features/Hive updates.exe`. One PC gets another version, by opening a new file or by going back to the one before, and
the others follow.

- **The wish.** On "My Hive" someone asks all PCs for the version of this one. That is a signed change to the Hive like any other, so it needs the
  same rights and password, reaches PCs that were off, and of two at the same time every PC picks the same one. It names the hash of the
  signed list of files and all features of that version. Each PC follows with the features it has. A PC whose user installs another version by hand has settled all wishes it knew. One that it hears
  of later still counts, because it was meant for every PC.
  A wish that was made beside new rules for the Hive, or beside the removal of whoever made it, doesn't count. Otherwise someone could pretend not to know them.
- **Fetching.** Each launcher does that for its own PC while nobody streams or works there from another PC. The feature's program takes the version
  from the `previous` folder or from the PCs that run it, in parts if no PC has everything. What none of them has comes from our releases or from a
  file someone picks. On the PC that gives it, the same program packs it anew from what is installed there, without an invitation.
  It has the normal rights of the user on both sides and decides nothing. It checks a file before it hands it over, so a PC that gives
  something else only costs time. A copy that broke off goes on where it stopped.
- **Installing** needs the rights of Windows, so the service does it, see `service/update.cpp`. It copies the file into the protected folder and lets the
  installed `Runner.exe` check every file in it against our signature. Only the exact version that the Hive asked for goes on. A program with
  the user's rights can't install anything else that way. In an open Hive it can ask for another version of ours, also an old one, as whoever
  controls a member PC manages that Hive.
- **The key.** A version only accepts the next one from the same publisher. Whoever has that key and may manage a Hive can run anything on its PCs.
- **Once.** A wish counts as settled as soon as the PC begins to install it. A version that doesn't start is not tried again until someone asks again.
- **Host and Viewer** always came along before they were features. So a PC only follows to such an old version if it has both, and one with such an old
  version only follows a PC that has every feature. Then it gets every feature, too.
- **Older versions.** Builds from before this feature can't read a wish. They count the other PCs as offline until someone installs a newer one there by hand.
  A new package format or `release` needs that, too.

## Offline packaging and trust

The public installer verifies the signed bundle before unpacking its
setup wizard and Hive creation tool. Both stay out of the private file.
A separately signed inventory binds the runner, paths, lengths and hashes.
Each PC can rebuild the private file offline from its installed base
and a new invitation. The invitation authenticates the household and the
release. It says nothing about features. The test publisher makes a key for each build,
or keeps one in a file for its Windows user. That is enough for PCs of our own. A public release needs a key that no program
can use without its owner. Never distribute a signing key.

The list of a version signs each component in advance. The installer
assembles selected components locally. The personalized outer
executable stays unsigned because packing changes its contents. Verify
each component's signature against our publisher before installation or
update. This does not authenticate the outer executable. Test Windows
warnings, antivirus and Smart App Control before release.

Each household gets its own key to establish membership and authenticate
settings inside ChubbyLight. Never add it to Windows certificate trust:
household membership grants no authority over other software.

Every device gets its own key, even with automatic joining. Pairing PINs
authorize one enrollment through an established authentication protocol.
Bind each code to the request, expire it promptly and limit attempts.
Each host enforces its own session policy independently of enrollment.

Require encryption by default. Only on explicitly trusted LANs may users
select Automatic (encrypt when supported) or Off for video and playback
audio. Always encrypt authentication, control, input, microphone, clipboard,
files, messages and agent traffic. Device authentication remains mandatory.
