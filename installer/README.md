# Mac port of The Witcher 3 (unofficial)

The Windows version of The Witcher 3 Remastered as a native application for Macs with Apple silicon. **The game is not
included.** The installer makes the application on your Mac from your own copy. Not connected with CD PROJEKT RED.

## You need

- a Mac with Apple silicon and macOS 15 or newer (so far tried only on an M5 with macOS 27.3), with 4 GB free for the installation
- the installed game from GOG in **exactly version 5.02**, as a folder with `bin` and `content` in it

The installer checks the version, and refuses any other and Steam. The game installs only on Windows: copy its folder from
there to the Mac.

## Installation

1. Open the `.dmg` and copy the installer out of it.
2. Open it. macOS will refuse, as Apple has not checked this application: go to System Settings → Privacy & Security, and
   choose Open Anyway next to its name.
3. Choose the folder of the game, then Install. It takes 3 to 4 minutes on an M5, longer on older Macs.

The game's folder has to stay where it is. Saves and settings are in `~/Library/Application Support/w3`, logs in
`~/Library/Logs`. To remove the port, delete `Witcher 3.app` from Applications, and those two if you want.

## Known limits

- With empty settings the game takes the full resolution of the screen: choose a smaller one, or the "60 FPS" setting.
- No ray tracing.

## When something goes wrong

The log of the installation is `~/Library/Logs/Witcher 3 Installer.log`, the one of the game `~/Library/Logs/Witcher 3.log`. Send them with
your model of Mac and version of macOS; they name your home folder, so look through them first. After a failure the installer goes on from where it stopped.

Licences and sources of what is inside: `NOTICES.md`, also in `Contents/Resources` of the installer.
