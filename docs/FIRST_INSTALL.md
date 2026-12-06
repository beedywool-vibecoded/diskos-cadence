# First install of this fork on your Disc

[Install (full guide)](INSTALL.md) | [Recovery](../RECOVERY.txt)

This is the short version for flashing **this fork** (diskOS 1.2.3 with the Material theme) from this checkout
on Linux (CachyOS). The full guide, [INSTALL.md](INSTALL.md), has every detail and error code.

**Which UI goes in?** The installer puts `payload/mq_ui` into the image. In this fork, `payload/mq_ui` is the
fork's own UI built from `ui/` (the Material theme included), the same way upstream ships its release UI.
Nothing is downloaded for the UI. To check, `sha256sum payload/mq_ui` matches the `SHA256=` line of the image's
`etc/diskos_manifest`, which the installer verifies before it will flash. The installer still checks everything it checks upstream: the FiiO zip's
size and SHA-256, the stock firmware version, the built image, the Disc's own firmware base before writing,
and a read-back after writing.

## Before you start

1. **Check the Disc's firmware.** On the Disc (stock UI): Settings > System Settings > About device. It should
   say **V2.57**. If it says something else, stop: the steps below are for V2.57 only. (The installer checks
   the Disc itself before writing anything; on a mismatch it stops with nothing written.)
2. **Back up the microSD card** (copy its files to the computer). The flash doesn't touch the card or your
   settings and music, but a backup costs nothing.
3. **Plug the laptop into power**, and use a good USB data cable plugged straight into the computer (no hub).

## One-time setup (already done on this computer, except step 4)

Already done: the Python environment (`.venv/`, with the packages from `requirements.txt`), the USB and
squashfs tools in `vendor/linux-x86_64/`, and FiiO's V2.57 zip.

4. **Allow USB access to the Disc** (needs your password once). In a terminal:

   ```bash
   cd ~/Documents/Projects/diskos-cadence
   sudo cp udev/70-diskos-maskrom.rules /etc/udev/rules.d/
   sudo udevadm control --reload-rules
   sudo udevadm trigger
   ```

   If the Disc was already plugged in, unplug it and plug it in again afterwards.

## Flash

5. **Put the Disc in flash mode.** Turn the Disc off. Hold **Volume Down** and plug in the USB cable. The screen
   stays black: that is normal.

6. **Check** (reads only, writes nothing):

   ```bash
   cd ~/Documents/Projects/diskos-cadence
   ./diskos-installer doctor
   ```

   It should find one Disc in flash mode and list the tools as present.

7. **Install:**

   ```bash
   ./diskos-installer install --firmware ~/Downloads/SNOWSKY_DISC_update_20260909_v257.zip --variant public --no-ota
   ```

   - `--variant public`: the normal build (no always-on root shell). Upstream recommends it.
   - `--no-ota`: switches off "Update diskOS" over Wi-Fi. Without it, the image would accept upstream's next
     signed update, and that update would **replace this fork's UI** with upstream's. To update the fork,
     you flash again.

   What you'll see:
   - Under a minute of preparing: it unpacks FiiO's zip, checks it is the pinned V2.57, builds the image
     (`image built: .../diskos_public.bin`) and checks the Disc is in flash mode.
   - A summary ending with **Proceed? [y/N]**. Read it, type `y`, press Enter.
   - Then the flash: about **20 minutes**, with progress. It first checks the Disc really runs V2.57; if not,
     it stops there with nothing written.
   - At the end: **diskOS flashed and verified.**

   While it runs: **don't unplug the cable, don't close the lid, don't let the computer sleep** (the installer
   blocks sleep itself, but don't suspend it by hand), and don't press the Disc's buttons.

8. **Restart the Disc** (only after "flashed and verified"): unplug the cable, then turn the Disc off and on
   again with the power button. The first start takes a little longer (diskOS installs its files from the
   image; no SD card step). It starts in diskOS.

9. **Turn on the Material theme**: Settings > Display > Theme > **Material**.

## Your stock backup: copy it somewhere else

During the install the installer saves a copy of the stock system (built from FiiO's zip) here:

```
~/.local/share/diskos-installer/stock/
```

(a folder `gNNNN` with `stock.bin`, `stock.sha256` and `stock.json`, and `current.json`). After a successful
install, **copy the whole `~/.local/share/diskos-installer` folder** to a USB stick or cloud drive. Don't
rename or edit anything in it.

## Going back to stock

- **Without flashing** (diskOS stays installed): on the Disc, Settings > Device > Default UI > **Stock**. To
  switch just once: hold **Volume Up** from power-on until the other UI appears.
- **Remove diskOS completely** (flashes the saved stock system back): put the Disc in flash mode (step 5), then

  ```bash
  ./diskos-installer restore-stock
  ```

  If the saved backup is gone, add `--firmware ~/Downloads/SNOWSKY_DISC_update_20260909_v257.zip`: it is rebuilt
  from FiiO's zip. Your settings and music stay.

## If something goes wrong

- **The installer stopped before the flash started** (an error before "Proceed?", or an `E3xx`/`F202` base check):
  nothing was written. The Disc still works as before. Read the message.
- **An error or a lost connection during the flash:** leave the Disc **plugged in and powered for at least
  25 minutes**, computer awake. Don't retry or unplug during that time. Then follow [RECOVERY.txt](../RECOVERY.txt).
- **The Disc won't start:** flash mode always works, because it is in the chip itself: turn it off, hold Volume
  Down, plug USB in, then run the install again or `./diskos-installer restore-stock`. Details:
  [INSTALL.md, Restore stock and recover](INSTALL.md#restore-stock-and-recover).
- Keep `~/.local/share/diskos-installer/last-flash.log` if you need help.
