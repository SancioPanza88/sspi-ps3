**SSPI PS3 1.2.0**

- **Six interface languages**: English is now the default. Italian, Spanish, Portuguese, Russian and French
  can be selected in *Settings › Language*. The bundled Inter font now includes Cyrillic glyphs.
  Existing 1.1.0 settings are migrated once to English and 8 download connections.
- **Cover art in the details screen**: catalogs can provide a `cover` URL for each title. Covers are downloaded
  in a background thread, decoded with jpgd, cached on the HDD (`userdata/covers`) and shown without blocking
  the interface. If a cover is missing or cannot be loaded, a placeholder is shown.
- **Faster, more stable downloads**: 8 connections by default, 4 MB chunks, 1 MB TCP and curl buffers,
  TCP keep-alive, up to 8 retries per chunk and a lower threshold for switching to parallel mode. Pausing still
  keeps all received data for the next resume.
- **Safer shutdown**: cover loading and downloads stop cleanly; the app waits at most a few seconds for the
  cover thread.

**Upgrade**: install `SSPI-PS3.pkg` over the previous version. Settings and the download queue are preserved.

**SSPI PS3 1.1.0**

- **Faster downloads**: up to 8 parallel connections (4 by default), larger network buffers and automatic
  fallback to one connection when the server does not support Range requests.
- **No more install freezes**: removed the webMAN MOD call while the app was open. Automatic install now uses
  the XMB install queue; the PS3 installs packages when you quit SSPI.
- **HDD or USB**: separate "Download to" and "Install / save to" settings, destination selectable per download
  (△ in the details screen). Game folders in GAMES, ISOs in PS3ISO/PS2ISO/PSXISO/PSPISO, automatic splitting of
  files over 4 GB on FAT32.
- **Smoother**: redraw only when needed; catalogs, library, USB and free space are read in the background.
- Fixes: duplicate-link detection and safe details refresh when a catalog changes.

**SSPI PS3 1.0.0**

First release: catalog search (JSON `sspi-ps3-catalog-v1` or TSV), resumable download queue, SHA-256
verification, ZIP/RAR/7z extraction, `.pkg` install through the XMB queue or Package Manager, USB import,
installed-content library and phone page with QR code.

Check the download with `SHA256SUMS.txt`.
