# ChubbyLight roadmap

## Phase 1 · Private beta

The device checks are complete. ChubbyLight is still in private testing. Everyday comparisons and final acceptance are pending.

- Windows PCs can host and view streams. Multiple viewers can choose different physical or virtual monitors. The host restores its monitor layout when the last viewer leaves.
- On Windows and Android, press Play to start or join a stream. A PC without a monitor can create a virtual display automatically. Open the picture to choose a screen or change options.
- Windows remembers the window mode, shortcut routing and multi-screen layout per PC. During a stream, participants can see who else is moving the mouse or typing.
- Android and iPhone can join a Hive, stream a Windows desktop, control it and forward a microphone. The iPhone app also runs on compatible Macs.
- Messenger supports grouped photos, files and voice notes. Windows also has Explorer sending, per-chat notifications and optional remote agent controls.
- Private testing covered network loss and reconnects, Wake-on-LAN, updates and rollback with the existing Hive.

## Phase 2 · Modular installation and updates

Built and tested on loopback and on two clean virtual PCs. The first release is an early test version.

- The personal `ChubbyLight.exe` is small. It proves that a PC may join, and each PC chooses its own features: Host, Viewer, both or neither.
  A Messenger-only PC can invite one that streams.
- **Use recommended settings** or **Customize** shows a summary before anything is installed. Settings → Features adds and removes features later without rejoining.
- One rule decides who may add devices and manage the Hive. Who can see and control a PC is decided on that PC alone, also during updates. New PCs ask first.
- Missing features come from the PC that adds a new one, from a file or from GitHub Releases. Every part is checked against our signature.
- Without internet everything works from a file. A PC without a network can be installed and joins later.

A small Mac hosting trial is still to come in this phase.

## Phase 3 · Native macOS

First stream one Mac display to Windows with sound, mouse and keyboard. Test permissions, reconnects and recovery.
Then complete native hosting and viewing, Messenger, file transfers, clipboard and agent support.

## Phase 4 · Reliability and public release

Test long sessions, sleep and wake, unreliable networks and upgrades across versions. Review distribution rights and
installation on clean systems before a public release.

One question remains open for shared play. Can two people use separate mice and keyboards in the same game?
