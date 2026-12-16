# TBox

A cover-art game launcher for the original Xbox, in the style of TCube and TStation.

## Install

1. Download `TBox.zip` from the latest release and unzip it.
2. FTP the `TBox` folder to your Xbox, for example to `E:\Apps\TBox`.
3. Start `default.xbe` in that folder from your dashboard.

## Making TBox the dashboard (EvoX M8 BIOS)

EvoX M8 boots `C:\evoxdash.xbe`. TBox comes with a small launcher, `boot\tboxboot.xbe`, that goes there: it starts TBox from its own folder straight away, with nothing on screen. Your backup dashboard starts instead only if TBox can't be found or has failed to start three times in a row. An update uploaded while TBox is running (saved as `default.xbe.new`) is put in place by the launcher at the next start.

1. Move UnleashX out of the way, as the backup: make `E:\Dashboards\UnleashX` and copy into it `C:\evoxdash.xbe` (renamed `default.xbe`) and UnleashX's other files from `C:\` (such as `config.xml` and its skins folder).
2. Rename `C:\evoxdash.xbe` to `C:\evoxdash_unleashx.xbe` (kept as a last resort).
3. Copy `boot\tboxboot.xbe` to `C:\evoxdash.xbe`.

The launcher looks for TBox at `E:\Apps\TBox\default.xbe` and the backup at `E:\Dashboards\UnleashX\default.xbe`; other paths go in `C:\tboxboot.cfg` (`tbox=` and `backup=` lines). **Menu → Backup dashboard** in TBox opens the backup.

## Video

TBox draws with the Xbox's graphics chip, swapping in each frame at the TV's refresh so there's no tearing. By default it uses 1080i (full 32-bit colour) if your Xbox's video settings allow it, then 720p, then 480. Pick a mode yourself in **Menu → Video**, then choose **Restart TBox to switch**.

If the picture is cut off on one side, move it with **Menu → Video → Picture position**.

If the picture doesn't work, add `renderer=software` to `tbox.cfg` (over FTP) to go back to the slower CPU drawing.

## FTP

TBox runs an FTP server while it's open, using the network settings saved on your Xbox (or DHCP if there are none). The address shows at the top of the screen and in **Menu → FTP**.

- Connect with FileZilla or WinSCP to that address, port 21.
- Name `xbox`, password `xbox`. Change them with `ftp_user=` and `ftp_pass=` lines in `tbox.cfg`.
- The top level shows your drives as folders: `/C`, `/E`, `/F` and so on.
- You can upload, download (and resume), rename, delete, and make or remove folders.
- Turn it off in **Menu → FTP**.

## Games

TBox looks in the `Games` folder on each drive (`E:\Games`, `F:\Games`, `G:\Games` and so on). Each game is a folder with a `default.xbe` inside. Games sorted into sub-folders one level down work too, for example `F:\Games\Racing\Some Game\default.xbe`.

Disc images packed with Repackinator (CCI files with an attach `default.xbe`) show up like any other game.

To look in other folders, open **Menu → Game folders → Add a folder...**, pick a drive and browse to the folder that holds your games. Select an added folder to remove it. These are saved as `path=` lines in `tbox.cfg`, which you can also edit by hand.

## Cover art

For each game, TBox uses the first of these it finds:

1. Art in the game's folder: `_resources\artwork\poster.jpg` (XBMC4Gamers), `cover`, `poster`, `folder` or `boxart` (`.jpg` or `.png`), or `default.tbn`.
2. TBox's own `covers` folder, named by title ID (`4D530004.jpg`) or by the game's name.
3. The title image built into the game's `default.xbe`, shown on a card with the game's name.

### Downloading box art

When TBox starts, it looks up every game without a cover by its title ID in the [xemu project's open Xbox database](https://github.com/xemu-project/xdb) and downloads the front cover over the network into the `covers` folder (as `<title ID>.jpg`). Covers appear as they arrive, and the progress shows at the top right. Turn it off, or run it again, in **Menu → Box art**.

## Controls

| Button | Games | Start screen |
| --- | --- | --- |
| A | Select | Start the game |
| B | | Back |
| Y | Switch view (carousel, grid, list) | |
| X | Random game | |
| L / R triggers | Previous / next letter | |
| Start | Menu | |

Start opens the menu: view, **File manager**, **Apps**, **Settings**, **System info**, About TBox, and power options (backup dashboard, restart, turn off).

## File manager

Browse every drive. **A** opens a folder (or starts a `.xbe`), **B** goes up, **Y** marks items, **X** opens actions: copy, move, paste here, rename, delete, new folder and size. Copies run in the background with a progress bar; **B** stops them. Renaming and new folders use the on-screen keyboard.

## Settings

- Games: game folders, box art, look for games again
- TBox picture: resolution and screen position
- Xbox video output (480p, 720p, 1080i, widescreen/letterbox), audio (stereo/mono/surround, Dolby Digital, DTS), language
- Date and time: time zone, daylight saving, set the clock
- Network: automatic (DHCP) or manual addresses, used when TBox restarts
- FTP: on or off (right away), user name and password
- Fan: automatic or a fixed speed
- Power light

The Xbox settings are saved in the console itself, the same place its own dashboard keeps them, so games use them too.

## System info

Processor and motherboard temperature, fan speed, Xbox version, kernel, serial number, regions, AV cable, IP and MAC address, and free space on each drive.

## Building

TBox builds with [nxdk](https://github.com/XboxDev/nxdk):

```
git clone --recursive https://github.com/XboxDev/nxdk.git ../nxdk
export NXDK_DIR=$PWD/../nxdk PATH=$PATH:$PWD/../nxdk/bin
make
```

## Credits

- nxdk by the XboxDev contributors.
- SDL2, SDL2_image and SDL2_ttf by Sam Lantinga and contributors (zlib licence).
- FreeType, libpng, libjpeg-turbo and zlib.
- Liberation Sans font (SIL Open Font License 1.1), see `licenses`.
- mbedTLS (Apache License 2.0), for downloading box art over HTTPS, see `licenses`.
- Box art from the xemu project's xdb database, which collected it from MobyGames.
