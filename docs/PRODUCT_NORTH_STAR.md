# ChubbyLight - product north star

ChubbyLight connects your PCs: stream, talk, copy files and let AI agents work from any one to any other.

- **The installer** is the public download. It tailors ChubbyLight to your needs and expectations
  and creates your `ChubbyLight.exe`.
- **Your `ChubbyLight.exe`** belongs to your household. Run it once on each PC. It is installer, host and
  client in one.

## Who it's for

- **Families** with a shared PC they want to reach, such as one in the living room.
- **Power users** with several PCs who find Moonlight and Sunshine too limited and annoying to set up.

PCs run Windows. Android devices can connect to PCs, and iOS should follow.

## Rules

1. **Reliable first.** A feature that sometimes fails isn't finished.
2. **Never worse than the original.** Streaming must be at least as fast, smooth and sharp as the
   unmodified Sunshine and Moonlight it is built on, judged anecdotally.
3. **Off means gone.** Every feature can be configured. One left out during setup can't be seen or used.
   At most a tiny inactive rest of it stays in your `ChubbyLight.exe`.

## Ways to connect

You pick one each time you connect to a PC:

- **Desktop.** Streams the main monitor and leaves the others alone.
- **Remote.** Turns the PC's monitors off and streams a virtual display instead. Monitors switching on don't
  disturb it, and the intended layout always comes back.

The first person to connect decides which screen is streamed, and everyone who joins sees the same one. They
share one mouse and keyboard, and everyone can play with a controller of their own. In Remote, the monitors
stay off until the last person leaves.

If you are on PC A controlling PC B, others can join through either one. Choosing A takes them straight to B.

## Features

**Streaming**

- **Any PC to any PC**, with picture, sound and input. One PC can keep several streams open.
- **See who's in control.** On the PC being controlled, the cursor is outlined in the other person's color with
  their name at its bottom right. In Desktop, the monitor is outlined in that color too. The person connecting
  sees a normal screen.
- **Multiple screens.** Every way to connect can stream two or more screens instead of one, on separate monitors
  or in one window. The cursor moves between them like on a normal PC.
- **Microphone.** Your voice reaches the other PC as a normal microphone. It uses Steam's driver or VB-CABLE if
  installed, otherwise our own signed driver.
- **Background mode.** Hide a stream without ending it.
- **Busy GPU.** When the PC's main GPU is overloaded, by a render or anything else, the stream moves to the
  integrated GPU or CPU without interruption.

**Between PCs**

- **Copy and paste.** Text, files and folders of any size, both ways. Interrupted copies continue.
- **Remote AI agents.** An agent on one PC can run commands, control programs and work with files on another. No
  extra account.
- **Messenger.** Very minimal: send short messages and files. Received files land on the desktop by default.
- **Hive updating.** Update one PC and the others follow, also when going back a version. Nothing updates by
  itself.

**Control**

- **Our own UI.** Simple and customizable. Every PC has its own picture, name and color.
- **Pause.** Stop streaming from this PC for 1 to 4 hours or until restart. Files and agents keep working.
- **Block or PIN.** Block a person's devices for a while, or require a PIN for this PC.

## Joining

- No PIN or password by default. Setup can require a password to install or for every session.
- `ChubbyLight.exe` works as an invitation, and each device then gets its own key. Any PC can remove a device or
  replace a leaked `ChubbyLight.exe`.
- Android devices join by scanning a code on a PC.

## Safety

- Being on the Wi-Fi is not enough to connect. Access from outside works only through Tailscale.
- Streaming, files and agents have separate permissions.
- Agent actions are logged on the PC they run on and can be stopped there.
- PCs install only updates released by us.
- No release without a security review of everything reachable from the network, by AI and by an independent
  expert.

