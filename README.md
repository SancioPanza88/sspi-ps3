![SSPI PS3](pkgfiles/PIC1.PNG)

# SSPI PS3 — Super Simple Package Installer for PlayStation 3

A PlayStation 3 (CFW or PS3HEN) port of [SSPI](https://github.com/Xyhlo/SSPI), the package manager for PS4.
Browse package catalogs you add yourself, download with **parallel connections** and automatic resume,
extract ZIP/RAR/7z, verify SHA-256 and **install** `.pkg` files (through the XMB install queue) or save them,
together with game folders and ISOs, to the **internal HDD or a USB drive**. Everything works with the
controller, plus a web page for your phone.

The interface is in **English by default** and can be switched to **Italian, Spanish, Portuguese, Russian or
French** from *Settings › Language*.

## Download

- **Release**: download `SSPI-PS3.pkg` from the [Releases](https://github.com/SancioPanza88/sspi-ps3/releases) page.
- **Latest build**: every push to `main` builds the package in
  [GitHub Actions](https://github.com/SancioPanza88/sspi-ps3/actions) and publishes it to the
  [`pkg`](https://github.com/SancioPanza88/sspi-ps3/tree/pkg) branch. Direct link, handy from the PS3 browser:
  `https://github.com/SancioPanza88/sspi-ps3/raw/pkg/SSPI-PS3.pkg`

| File | Purpose |
| --- | --- |
| `SSPI-PS3.pkg` | Installable package (retail-signed, works on CFW and HEN) |
| `SSPI-PS3-debug.pkg` | Unfinalised variant, only if your CFW requires it |
| `EBOOT.BIN` | Pre-signed executable, for manual updates of `/dev_hdd0/game/SSPI00001/USRDIR` |

## Requirements

- PS3 with **CFW** (e.g. Evilnat) or **PS3HEN** enabled, any 4.xx firmware.
- Internet connection.
- Optional: **webMAN MOD** or multiMAN to launch game folders and ISOs saved in `GAMES` / `PS3ISO`.

## Installation

1. Copy `SSPI-PS3.pkg` to the root of a **FAT32** USB drive.
2. On HEN, enable HEN first. Then open **Game › Package Manager › Install Package Files › Standard**
   (on CFW: *Install Package Files*).
3. Launch **SSPI PS3** from the Game column.

## First steps

1. **Add a source** (a package catalog, see [docs/CATALOG.md](docs/CATALOG.md)):
   - from your **phone**: open *Settings* and scan the QR code (same Wi-Fi network), then paste the catalog URL;
   - or *Settings › Add source from URL* using the on-screen keyboard;
   - or put a `.json`/`.tsv` file on a USB drive and import it from *Downloads › △ USB*.
2. **Search** by title or Title ID (`NPUB30001`), open a result and press ✕ to download
   (□ queues everything in order: base game › updates › DLC).
   In the details screen, △ switches the **destination** of that download (HDD or a connected USB drive).
3. Follow the progress in the **Downloads** tab. When the destination is the HDD:
   - *Automatic install* (default): the `.pkg` goes into the system install queue and the PS3 installs it
     **when you quit SSPI and return to the XMB** (restart the console if it does not start);
   - *Package Manager*: the `.pkg` is in `/dev_hdd0/packages`; install it from
     **Game › Package Manager › Install Package Files › Standard**.

## Controls

| Button | Action |
| --- | --- |
| Cross ✕ | Open / download / main action (pause, resume, retry, install) |
| Circle ○ | Back / cancel |
| Square □ | Search keyboard · Download all · Remove |
| Triangle △ | Refresh sources · Destination (Details) · Install from USB · Rescan |
| L1 / R1 | Switch tab (Search, Downloads, Library, Settings) |
| L2 | Region filter (Search) · Queue filter: All/Active/Attention (Downloads) |
| R2 | Jump to Downloads |
| SELECT | Pause / resume all downloads |
| START | Clear finished downloads · Confirm on the keyboard |

On Japanese consoles (Circle = confirm) ✕ and ○ are swapped automatically.

## Features

- **Sources**: JSON catalogs (`sspi-ps3-catalog-v1`) or TSV files with direct links, refreshable with one button.
- **Search** with the same logic as SSPI PS4: exact Title ID, title, all words, Roman numerals (*II* = *2*),
  region variant grouping and a region filter.
- **Fast downloads**: up to 8 parallel connections (default 8), 2 MB chunks written in order, larger TCP and
  curl buffers, TCP keep-alive and 8 retries per chunk; if the server does not support partial requests (or the
  parallel request fails for any other reason) SSPI automatically continues from the data already received with a
  single connection, so a download never stays stuck at 0%.
- **Cover art**: the details screen shows the cover from the catalog (`cover` field). Covers are downloaded in
  a background thread, cached on the HDD (`userdata/covers`) and never block the interface; they are resized with
  a smoothing filter (weighted average when shrinking), so they stay crisp instead of looking blurred or jagged.
- **Download queue** with **resume** after pause, error or app restart (without losing received data), speed,
  ETA and free-space checks. Pause, remove and the server check take effect immediately (even while SSPI is
  still connecting), and a download left in progress when the console is turned off resumes by itself at the
  next start. Quitting to the XMB saves the queue and takes at most half a second.
- **SHA-256 verification** when the catalog provides it.
- **Archives**: ZIP, RAR (including multi-part `.partN.rar` and password-protected) and 7z; contained `.pkg`
  files are extracted and prepared.
- **Separate download and destination devices** (download to USB and install to HDD, or vice versa):
  - `.pkg` → HDD: automatic install from the XMB or `/dev_hdd0/packages`; → USB: root of the drive, ready for
    *Package Manager › Install Package Files* (the system still installs `.pkg` files on the internal HDD);
  - game folders (`PS3_GAME`) → `GAMES`, ISO images → `PS3ISO` / `PS2ISO` / `PSXISO` / `PSPISO`, on HDD or USB,
    ready for webMAN MOD / multiMAN;
  - on FAT32, files over 4 GB are split (`.66600…` for folders, `.iso.0…` for PS3 ISOs); a `.pkg` over 4 GB
    destined for USB is saved to the HDD instead.
- **USB → HDD**: install `.pkg` files, ISOs and archives from `/dev_usb00x`, and import catalogs.
- **Library**: list of content in `/dev_hdd0/game` (from `PARAM.SFO`) with the installed version; search results
  show *Installed vX.XX*; ✕ searches for updates to that title.
- **Phone page** (port 8333, protected by a pairing code): add direct links (including multi-part RAR sets),
  add sources, pause/resume/remove/install downloads.
- **Six interface languages**: English (default), Italian, Spanish, Portuguese, Russian and French.

### Differences from the PS4 version

| PS4 (original) | PS3 (this port) |
| --- | --- |
| C# on the Mono runtime + GoldHEN | Native C with PSL1GHT, software renderer on RSX |
| Resident background worker | The PS3 does not run homebrew in the background: downloads advance while the app is open and resume after a restart |
| System BGFT installation | XMB install queue (`/dev_hdd0/vsh/game_pkg`) or Package Manager |
| Debrid services (Real-Debrid, TorBox…) | Not included: direct links only |
| PS4 cover art, themes, GoldHEN plugins | Not applicable to PS3 |
| Community source directory | Only sources you add yourself |

### Notes

- **FAT32** drives do not accept files over 4 GB: if the download area is on USB, larger files are downloaded
  to the HDD automatically.
- SSPI **no longer** calls webMAN MOD to install while the app is open: webMAN only allows that from the XMB and
  the request could freeze the console. Automatic install uses the system queue.
- The interface redraws only when something changes, leaving the CPU free for downloads.
- HTTPS uses polarssl (TLS 1.2) with the certificates in `cacert.pem`. If a server cannot be verified you can
  disable *Verify HTTPS certificates* in Settings.
- App data (settings, queue, catalogs, cover cache): `/dev_hdd0/game/SSPI00001/USRDIR/userdata`.

## Build

The official build runs in GitHub Actions (`.github/workflows/build.yml`) with the prebuilt PSL1GHT toolchain
from [bucanero/ps3toolchain](https://github.com/bucanero/ps3toolchain) in an Ubuntu 20.04 container.
For a release, create a `vX.Y.Z` tag: the workflow publishes the packages on the Releases page.

Locally, with `PS3DEV`/`PSL1GHT` set:

```sh
make pkg            # produces SSPI-PS3.pkg and SSPI-PS3.gnpdrm.pkg
```

Host test on Linux (same logic and interface, frames saved as images):

```sh
make -f tools/host.mk
SSPI_ROOT=/tmp/sspi SSPI_SCRIPT=script.txt SSPI_SHOTS=/tmp/shots ./host/sspi-host
```

`tools/gen_font.py` regenerates the Inter font atlas, `tools/gen_i18n.py` regenerates the translation tables
and `tools/gen_images.py` the logo.

## License

Original SSPI code and this port: [MIT](LICENSE). Third-party components:
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
