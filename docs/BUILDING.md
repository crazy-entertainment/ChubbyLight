# Windows x64 development build

Use PowerShell 7 in the checkout. Run `pwsh -NoProfile -File scripts/build.ps1`
in a separate process. It builds everything once: the host, the client, the service
and every optional feature. It compiles at low priority on up to 12 processors and runs
the service tests. Use `host`, `client` or `service` as the last argument to rebuild one
part, and `test` to test setup, launcher and settings offscreen.

An optional feature is a folder in `features` with its own `CMakeLists.txt` and one line in
`core/CMakeLists.txt`. It ends up as a file of its own in `m5/build/features`. Host and Viewer come from the two upstream builds instead.
[The architecture](ARCHITECTURE.md#optional-features) explains how it connects.

The scripts use the workspace's `.devtools` alongside the checkout. They expect the checkout in a folder named `CreationsFinal` with a folder `Creations`
beside it, whose `.devtools` has the Visual Studio Build Tools and Node.js. The paths are at the top of `scripts/*.cmd`, `scripts/host.sh`,
`scripts/Stage-Runtime.ps1` and the `build.cmd` files in `tests`. Change them there if yours differ.
Keep Qt 6.12.0 MSVC x64, jom and MSYS2 UCRT64 (GCC 16.2, CMake, Ninja and
Sunshine's Windows dependencies) under `shared`. Use the workspace VS 2022
Build Tools and Node.js. Missing libraries download on the first build.
For an offline build, cache these under `.devtools/ChubbyLight`:

- `deps/qt-media`: from the Qt 6.12.0 MSVC x64 qtmultimedia add-on, keep the release
  Qt6Multimedia and Qt6MultimediaQuick DLLs in `bin`, the Windows backend in
  `plugins/multimedia` and the release plugin, qmldir and Video.qml in `qml/QtMultimedia`.
  Keep the add-on's FFmpeg binaries out of this directory to avoid shadowing the streaming libraries.
- `deps/moonlight-v19`: Moonlight Qt dependencies v19 x64,
  as extracted by `upstream/moonlight/setup-deps.ps1` in a scratch copy.
  Keep OpenSSL at 3.6.5 or newer.
- `build/sunshine/_deps`: unpacked `ffmpeg` from build-deps
  v2026.910.121303 (Windows AMD64), Boost 1.89.0 in `boost-src`, and
  `nv_codec_headers_{11,12,13,13_1}-src` at the revisions in
  `third-party/build-deps/package-lock.cmake`.

Under `.devtools/ChubbyLight`, `src` holds disposable source copies.
The build produces the host, `cmake-build-host/sunshine.exe`, the launcher in `run-launcher`
and Moonlight as `Viewer.dll` in `run-viewer`. None of them runs by itself. Stage them with the service as shown below.

## Installer checks

The tests use a temporary publisher key, a stand-in runtime and sample invitation bytes.

```powershell
pwsh -NoProfile -File tests/packaging/Test-Packaging.ps1 -Out "../.devtools/ChubbyLight/m5/pack-$([guid]::NewGuid())"
```

## Complete build

Use fresh output directories. The test publisher key is temporary. Keep the personal file private.

```powershell
$work = '../.devtools/ChubbyLight'
$stage = "$work/m5/run-$([guid]::NewGuid())"
pwsh -NoProfile -File scripts/build.ps1
if ($LASTEXITCODE) { throw 'Build failed' }
& scripts/Stage-Runtime.ps1 -ClientDir "$work/run-launcher" -ViewerDir "$work/run-viewer" -HostDir "$work/cmake-build-host" `
    -ServiceDir "$work/m5/build/service" -FeatureDir "$work/m5/build/features" -Out $stage
& tests/packaging/New-TestPublisher.ps1 -RuntimeDir $stage -PrepareUI "$work/preparer/PrepareUI.exe" `
    -PrepareHive "$work/m5/build/PrepareHive.exe" -Out "$stage-publisher"
& tests/packaging/Test-Selections.ps1 -Stage $stage
& tests/Test-StreamWorker.ps1 -Executable "$stage/client/ChubbyLight.exe"
& tests/host/Test-Admission.ps1 -HostDir "$stage/features/Host"
& tests/Test-Roles.ps1 -Preparer "$stage-publisher/ChubbyLightSetup.exe"
foreach ($mask in 768,772,776,784,1023) {
    & tests/Test-Household.ps1 -Executable "$stage/ChubbyService.exe" -Selection $mask -Preparer "$stage-publisher/ChubbyLightSetup.exe"
}
```

Which tick in Setup brings which optional file along comes from `features/*/feature.json`. A selection is the sum of the bits in there. Tests that
stream need Host (256) and Viewer (512). `tests/Test-Roles.ps1` covers PCs with only one of them or neither.

`ChubbyLightSetup.exe` is the file to publish, and the only one. The notes of a release have to link to its source code and to `licenses/Source code.txt`,
and the source of a release is the commit with its tag. Setup looks for it in our releases on GitHub, first in the one with the tag
`build-` and the first 16 letters of the hash of its list (`--verify 0 <file>` prints it), then in the latest. Tests can name another place with
`CHUBBYLIGHT_RELEASES`. `tests/client/Test-Components.ps1` downloads features from the page of another PC and from files:

```powershell
& tests/client/build.cmd "$stage-client"
& tests/client/Test-Components.ps1 -Preparer "$stage-publisher/ChubbyLightSetup.exe" -Service "$stage/ChubbyService.exe" -Tool "$stage-client/components-test.exe"
```

Run `tests/Test-Service.ps1` after any change to the Windows service or the installation.
It installs a second copy named `ChubbyLight-Test` for the whole PC, streams both ways
on loopback, checks the rights of every process and removes itself again:

```powershell
& "$stage-publisher/ChubbyLightSetup.exe" --prepare 1023 "$stage-setup.exe" | Out-Host
& tests/Test-Service.ps1 -Installer "$stage-setup.exe" -Creator "$work/m5/build/PrepareHive.exe"
```

Run `tests/Test-Updates.ps1` after any change to the package, the installation or "Hive updates". It installs a copy named `ChubbyLight-Follow`, which
follows a second PC to another version and back, and removes itself again. It streams nothing. Of the versions it needs, the first three
come from publishers made with the same `-Key <file>`: any build, a second one of the same files, and one whose `ChubbyService.exe` is another program.
The last one comes from a publisher without a key.

PCs that shall follow each other need builds with the same key. The file is made on first use, and every program of the Windows user who
made it can use it. PCs trust whatever is signed with it, so give tests a key of their own, and never put one into Git or a package.

`messenger-test.exe <Messenger.exe> <empty folder>` from the service build sends messages and files between two made-up PCs, with one that is
off, a connection that breaks and nonsense from the other side.

`microphone-test.exe <Microphone.exe>` from the service build sends a tone through the microphone of the feature and listens to
it like another program would. It makes no sound. The PC needs Steam's microphone or VB-CABLE.

`tests/client/build.cmd <folder>` checks when the numbers over a stream appear and leaves pictures of them in the folder.

`tests/features/Test-Agents.ps1` lets an agent on one PC work on another one, both on loopback, with commands,
files, the screen, refusals and stopping. `tests/features/Test-Copy.ps1` copies and pastes between three PCs that are
window stations with clipboards of their own, for which it needs administrator rights. Both take the programs from the
service build.

`tests/Test-Welcome.ps1` adds a PC with the download page and a knock, with a no, a yes, strangers and a page that closes.

`tests/Test-Network.ps1` covers lost broadcasts and a PC that hangs. `tests/Test-EndStreams.ps1` checks
that a stream ends at once when a PC is blocked or removed, Privacy mode starts or the service crashes.
It also ends the host before the first
picture, and the viewer must still get one. Add `-Screens` for two screens, or `-Desktops` for only the
stream on a Windows desktop of its own, while nobody uses the PC. Two copies on one PC would keep hosts ready on the same ports, so tests
turn sharing off on one of them:

```powershell
& tests/Test-Network.ps1 -Executable "$stage/ChubbyService.exe" -Creator "$work/m5/build/PrepareHive.exe"
& tests/Test-EndStreams.ps1 -Publisher "$stage-publisher/ChubbyLightSetup.exe" -Creator "$work/m5/build/PrepareHive.exe" -Monitor '\\.\DISPLAY3'
```

For `Test-Household.ps1`, add `-Access` for protected setup, a second administrator, invitation
replacement and rejoining. Run separately with `-Stream` on an interactive
desktop to check encrypted video both ways on loopback. Add `-Monitor` with a
Windows device name to keep the viewers off the monitors in use. Add `-Shortcut`
to compare closing the viewer with the emergency stop. Loopback disables
remote input and host audio. Use `-Selection 772` to include Remote. Loopback
rejects virtual display requests. To test switching, connect from a second
PC to a host with SudoVDA and check the original layout after disconnect.
Run `-Stream -Multiple` separately to open two viewers in one service.
It uses three enrolled profiles and two loopback addresses. It checks a
cancelled PIN request, reconnect, viewer crash and emergency stop.
With two local displays it also verifies secondary capture in the host log.
Multiple screens adds 8 to the selection of 768. With two active displays, run
`-Stream -Screens -Selection 780` with `-Preparer` for two crossed outputs under one PIN. Features only
load from a signed installation.
Add `-Combined` to test one window and `-Shortcut` to check focus by
clicking its right-hand image. Repeat with 772 to verify rejection.
Each additional output needs another port range stepped down by 32 from
48728–48754. An installed ChubbyLight uses the range from 48984 on. On a free PC with SudoVDA, run `tests/remote/Test-VirtualDisplays.ps1`
with `-Remote` pointing to the staged `features/Remote.exe`. It temporarily replaces the
physical displays and checks restoration. Use `-Count` for more displays and `-Beside`
to add them next to the physical ones. `-Monitors` adds displays that stand for further monitors in
unusual places, and `-Crash` kills the program, after which Windows alone has to restore everything.
To check the launcher's transitions without a stream, build the stand-in service
and run the real launcher against it on a free monitor. The test records what is
visible and fails on black frames or a glimpse of the desktop:

```powershell
$out = "$work/m5/launcher-$([guid]::NewGuid())"
& tests/launcher/build.cmd "$out-build" "$work/m5/build/include"
& tests/launcher/Test-Launcher.ps1 -ClientDir "$stage/client" -Service "$out-build/FakeService.exe" `
    -Monitor '\\.\DISPLAY1' -Out $out
```

Repeat with `-Windowed` and a new output folder.

Shortcut tests wait for keyboard focus. Activate the named test viewer
if Windows leaves it behind another window.
Open `ChubbyLightSetup.exe` to create the private installer. Open the resulting
file on the preparing PC and each other test PC. PowerShell callers of
the GUI installer should pipe to `Out-Host` to wait for the exit code.

## Android app

It needs Java 17, Gradle 9.7.1, and an Android SDK with platform 37.0, build tools 36, NDK 29.0.14206865 and CMake 3.22.1. Clone
[Moonlight for Android](https://github.com/moonlight-stream/moonlight-android) v12.2 (`b48494c`) with its submodules
next to the checkout and change nothing in it. Its OpenSSL is used for our part, too.

```
gradle -p phone :app:assembleNonRootDebug -Pengine=<Moonlight> -Pjson=<include/nlohmann> -PbuildFolder=<empty folder>
```

Add `-Pandroid.injected.build.abi=arm64-v8a` to build for one kind of processor only. With `:hive:assembleDebugAndroidTest` and `x86_64`
it builds the test for `tests/Test-Phone.ps1`, where a virtual phone joins a Hive on this PC, meets it and gets removed. With
`-Stream` and the service of an installed ChubbyLight it also opens and ends a stream, without its picture, reaches the feature "Microphone"
and exchanges messages and files, which land in a folder of the test and are deleted from the Downloads of the phone.

`:app:assembleNonRootDebugAndroidTest` builds the Android test package. Install it next to the matching app.
Use a disposable English emulator with fresh app data for each of `-e picker yes` and `-e buttons yes`.
The picker suite uses synthetic peers and tests stream defaults, monitor selection, Back, large text,
photo albums and voice notes. It exercises the microphone, writes local test files and changes the
emulator clipboard. Never clear a real phone to run these tests. A successful instrumented run ends
with `DONE` and result code `-1`. The adb process exit code alone can miss an assertion failure.

With the name of
a PC it streams from there and touches the screen with several fingers, so show a page on that PC that lists what arrives. With
`-e buttons yes` instead it tries the microphone and the speech bubble on a virtual phone in English where the app is new. With `-e copies 10.0.2.2:<port>` a virtual phone copies
and pastes with this PC, where `copy-test.exe --phone <Copy and paste.exe> <port>` from the service build gives the feature a clipboard of its own.

```
adb -s <serial> shell am instrument -w -e pc <name> com.crazyentertainment.chubbylight.test/chubby.phone.Touch
```

## Source baseline

`licenses` is part of the program. When a library or its version changes, change "Source code" there and the text of its license.

`upstream` contains Moonlight Qt v6.2.0 (`de2467e`) and Sunshine
v2026.914.233613 (`63d35f7`) with their licenses and the submodule sources
needed on Windows, and QR Code generator v1.8.0. The codecs come prebuilt. To take over a new version, replace
the sources, put our changes back and run `scripts/Trim-Upstream.ps1`, which removes
the folders the Windows build never reads. Keep our edits in these trees small.
Product code lives in `client`, `host` and `features`.
