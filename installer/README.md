# Mac port of The Witcher 3 (unofficial)

The Windows version of The Witcher 3 Remastered as a native application for Macs with Apple silicon. **The game is not
included.** The installer makes the application on your Mac from your own copy. Not connected with CD PROJEKT RED.

## You need

- a Mac with Apple silicon and macOS 26.4 or newer (so far tried only on an M5 with macOS 27.3), with 4 GB free for the installation
- the game from GOG in **exactly version 5.02**, one of these:
  - the offline installer as GOG gives it to download: `setup_….exe` and all its `.bin` files (95 GB) in one folder, with their
    names unchanged. The installer unpacks them; the game then takes 65 GB in English, 69 GB with one language more, 100 GB with all
  - or the folder of the installed game, with `bin` and `content` in it, copied from Windows

The installer checks the version, and refuses any other and Steam. Of the downloaded files it checks each part before it
is used, and says which `.bin` is missing or damaged. It changes nothing in them. If the GPU of the Mac
lacks what the game needs, the installer says so at the start.

## Installation

1. Open the `.dmg` and copy the installer out of it.
2. Open it. macOS will refuse, as Apple has not checked this application: go to System Settings → Privacy & Security, and
   choose Open Anyway next to its name.
3. Choose the folder with the downloaded files, then the place for the game and its languages; or choose the folder of an
   installed game.
4. Install. The building takes 3 to 4 minutes on an M5, longer on older Macs. The unpacking before it depends on the disks:
   all languages from a USB disk took 6 minutes.

The game's folder has to stay where it is; the downloaded files may go. Saves and settings are in `~/Library/Application Support/w3`, logs in
`~/Library/Logs`. To remove the port, delete `Witcher 3.app` from Applications, and those two if you want.

## Known limits

- With empty settings the game takes the full resolution of the screen: choose a smaller one, or the "Smooth" setting.
- No ray tracing.

## When something goes wrong

The log of the installation is `~/Library/Logs/Witcher 3 Installer.log`, the one of the game `~/Library/Logs/Witcher 3.log`. Send them with
your model of Mac and version of macOS; they name your home folder, so look through them first. After a failure the installer goes on from where it stopped.

Licences and sources of what is inside: `NOTICES.md`, also in `Contents/Resources` of the installer.
