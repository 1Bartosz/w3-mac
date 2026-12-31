<div align="center">

<img src="../docs/images/icon.png" width="96" alt="A sword that points down into a tray">

# Installing the port

**From the files you downloaded from GOG to a game in your Applications folder.**

</div>

> [!IMPORTANT]
> **The game is not included.** The installer makes the application on your Mac from your own copy.
> An unofficial project, not connected with CD PROJEKT RED.

## Before you start

- [ ] A Mac with **Apple silicon** and **macOS 26.4 or newer**. So far only an M5 with macOS 27.3 was tried
- [ ] The game from GOG in **exactly version 5.02**, as one of these:
  - the offline installer: `setup_….exe` and all its `.bin` files (95 GB) in one folder, with their names unchanged
  - the folder of the installed game, with `bin` and `content` in it, copied from Windows
- [ ] **4 GB** of free space for the building and, for the files from GOG, space for the unpacked game:

| Languages | The game takes |
|---|---|
| English | 65 GB |
| English and one more | 69 GB |
| All | 100 GB |

## Five steps

1. **Open the `.dmg`** and copy the installer out of it.
2. **Open the installer.** macOS will refuse, as Apple has not checked this application: go to System Settings → Privacy &
   Security, and choose Open Anyway next to its name.
3. **Choose your files**: the folder with the downloaded files, then the place for the game and its languages; or the folder of
   an installed game.
4. **Install.** The building takes 3 to 4 minutes on an M5, longer on older Macs. The unpacking before it depends on the disks:
   all languages from a USB disk took 6 minutes.
5. **Play.** `Witcher 3` is in Applications.

> [!TIP]
> With empty settings the game takes the full resolution of the screen, which is a lot. Choose a smaller one, or turn on "Smooth" in
> the display menu.

**To update**, run a newer installer and choose the folder of the installed game. Saves and settings stay.

## Good to know

- **What may go:** the installer and the downloaded files. **What has to stay:** the game's folder, where it is.
- **Your files are safe.** The installer changes nothing in them. It checks each part of the download before it uses it, and says which
  `.bin` is missing or damaged. It refuses other versions and Steam.
- **No wasted time.** If the GPU of the Mac lacks what the game needs, the installer says so at the start.
- **Saves and settings** are in `~/Library/Application Support/w3`.
- **To remove the port**, delete `Witcher 3.app` from Applications, and that folder if you want the saves gone too.
- **No ray tracing.**

## When something goes wrong

Start the installer again: it goes on from where it stopped. If that does not help, [open an issue](../../../issues/new/choose) with your
model of Mac, the version of macOS and the log:

| Log of | File |
|---|---|
| the installation | `~/Library/Logs/Witcher 3 Installer.log` |
| the game | `~/Library/Logs/Witcher 3.log` |

The logs name your home folder, so look through them first.

---

Licences and sources of what is inside: [NOTICES.md](NOTICES.md), also in `Contents/Resources` of the installer.
