# Setup

[Back to README](../README.en.md) | [日本語](setup.md)

## Requirements

An M5Stack ATOMS3R with Atomic Voice Base or an M5Stack StackChan, a USB-C cable, and Chrome or Edge on a PC. To build locally, use ESP-IDF 5.4.4. To serve the pages locally, use Python 3.

<a id="s5"></a>

## Using the public site

With Chrome / Edge on a PC you can set up and flash the ATOMS3R from the public site (GitHub Pages), with no clone and no Python.

| Page | URL | Connects over |
|---|---|---|
| Settings page | https://kabayan.github.io/nonkiai/ | Bluetooth (Web Bluetooth) |
| Flashing page | https://kabayan.github.io/nonkiai/model-flasher.html | USB (Web Serial) or Bluetooth (the switch at the top of the page) |

- The flashing page can write what is included in this repository: the width-256 v5 pf voices (female2pf and man6qx), the English voices female2 (EN) and man2 (EN) with their matching English dictionary, the common dictionary, the user dictionary, the prebuilt app, the wake-word weights (just one: 「のんきちゃん」) and the whole image; when a StackChan is connected, the StackChan app and whole image. They are the same bytes the local relay server (see "Flashing from the browser" below) returns, placed as static files. Where a button or a sentence says 「中継サーバ」 (relay server), on the public site it means these bundled files served together with the page.
- The public site holds the commit that was last synced (the app is the prebuilt one in `firmware/prebuilt/`, whose source commit is in `build-info.json`). `docs/` is rebuilt at every sync, so it is not edited by hand.
- The steps (USB, Bluetooth, writing the whole image) and the fact that the current contents cannot be restored are the same as in "Flashing the device" and "Flashing from the browser" below.

<a id="s6"></a>

## Build

You need:

- M5Stack ATOMS3R and Atomic Voice Base (or an M5Stack StackChan), and a USB-C cable
- ESP-IDF 5.4.4 (the version is pinned in `firmware/dependencies.lock`)

Run in a shell where ESP-IDF's `export.sh` has been sourced:

```sh
cd firmware
idf.py set-target esp32s3
idf.py build
```

For StackChan, build with a separate build directory and configuration (the partition table is the 16 MB `partitions_stackchan.csv`):

```sh
cd firmware
idf.py -B build_stackchan -D SDKCONFIG=sdkconfig.stackchan -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.stackchan" build
```

The StopWatch build also uses its own build directory and settings (the partition table is the same `partitions.csv` as the ATOMS3R). The first time, follow the build with `flash` to write everything (app, voice model, dictionary and recognition weights).

```sh
cd firmware
idf.py -B build_stopwatch -D SDKCONFIG=sdkconfig.stopwatch -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.stopwatch" build
idf.py -B build_stopwatch -D SDKCONFIG=sdkconfig.stopwatch -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.stopwatch" -p <PORT> flash
```

Before the first flash of a StopWatch that had other firmware on it (the factory firmware, for example), erase the settings area and the user dictionary area (data of the previous firmware is left there). If flashing fails, keep USB connected, hold the power button (the green LED blinks) to enter download mode, and try again.

```sh
python -m esptool --chip esp32s3 -p <PORT> erase_region 0x9000 0x6000
python -m esptool --chip esp32s3 -p <PORT> erase_region 0x795000 0x6B000
```

The sources and weights are in the repository. The only things fetched from the network at build time are ESP-IDF's dependency components.

<a id="s7"></a>

## Flashing the device

<a id="s8"></a>

### Flash without building (easiest)

Even without ESP-IDF, you can flash the prebuilt set (`firmware/prebuilt/`) as it is. It holds the same things `idf.py flash` writes (bootloader at 0x0, partition table at 0x8000, app at 0x10000, the female2pf voice model at 0x1D7000 (the v5 pf voice, width 256; it has no voice value record), the dictionary at 0x321000 and the speech recognition weights at 0x601000). The user dictionary (0x795000) is not included (`idf.py flash` does not write it either; see "User dictionary" below). `firmware/prebuilt/build-info.json` records which source commit it was built from. The prebuilt set for StackChan is `firmware/prebuilt-stackchan/` (the same contents plus the subtitle font at 0x800000; to flash it with esptool, run the same command in that directory).

Either method overwrites what is on the ATOMS3R now, and it cannot be restored.

**From the public site** (only Chrome / Edge; no clone, no Python)

1. Open https://kabayan.github.io/nonkiai/model-flasher.html.
2. Click 「端末に USB で接続」 (connect over USB) and pick the ATOMS3R's port.
3. Under 「全体を書く（idf.py flash と同じ）」 (write the whole image), click 「中継サーバの一式を取得」 (fetch the set; on the public site it is the prebuilt set placed there), then 「全体を書く」 (write all).

**From the browser** (only Python 3 and Chrome / Edge; the page is served locally)

1. In the repository root, run `python3 tools/model_flasher_server.py` and open http://localhost:8095/.
2. Click 「端末に USB で接続」 (connect over USB) and pick the ATOMS3R's port.
3. Under 「全体を書く（idf.py flash と同じ）」 (write the whole image), click 「中継サーバの一式を取得」 (fetch the set from the relay server), then 「全体を書く」 (write all).

See "Flashing from the browser" below for details.

**With esptool** (one command)

```sh
pip install esptool
cd firmware/prebuilt
esptool.py --chip esp32s3 -p <PORT> write_flash @flash_args
```

`<PORT>` is the ATOMS3R's serial port (`/dev/ttyACM0` on Linux, `COM3` etc. on Windows). With esptool v5 you can also write `esptool --chip esp32s3 -p <PORT> write-flash @flash_args`. The ATOMS3R restarts when writing finishes.

<a id="s9"></a>

### Where the files are

The files to flash are at these places in the repository.

| File | Contents | Used by |
|---|---|---|
| `artifacts/tts-r256/female2pf-v5-r256-int8.bin` | Voice model female2pf (the v5 pf female voice, width 256; the default; no voice value record) | `idf.py flash`, flash without building, browser (listed in the voice list) |
| `artifacts/tts-r256/man6qx-v5-r256-int8.bin` | Voice model man6qx (the v5 pf male voice, width 256) | `idf.py flash` (set with `-DNK_MODEL_BIN`), browser (listed in the voice list) |
| `firmware/data/sanotts/v5/userdict_v5_20261129d_region.bin` | Region image of the user dictionary (v5-20261129d, paired with the pf voices, with English words; 438,272 B) | Written separately (at 0x795000; neither `idf.py flash` nor the prebuilt set writes it), or from the browser over USB (「手元のユーザー辞書の領域イメージ」, the local region image picker) |
| `firmware/data/sanotts/v5/userdict_region.bin` | Region image of the old 5-word user dictionary (64 KB; no English words) | Browser over USB (a spare: choose it with 「手元のユーザー辞書の領域イメージ」; the relay server serves it only in the partition-table migration set). It fits both the current and the previous partition table |
| `firmware/data/sanotts/k1_dict_4mb.bin` | Kanji dictionary | `idf.py flash`, browser |
| `firmware/data/stt32/sing/weights_partition.bin` | Speech recognition weights (21 outputs; the "sing", "thank you" and "story" commands work; WKH3 format) | `idf.py flash`, browser (the "のんきちゃん" entry of the wake-word list). The weights the prebuilt set (`firmware/prebuilt/`) writes are also this file, the one its `flash_args` points to |
| `firmware/build/nonkiact2_sampler.bin` | App (created by a build) | `idf.py flash`, browser |
| `firmware/prebuilt/` | Prebuilt bootloader, partition table and app, plus the list of write addresses (`flash_args`, `flasher_args.json`) | Flash without building |
| `firmware/prebuilt-stackchan/` | The prebuilt set for StackChan (its `flash_args` also writes the subtitle font `firmware/data/fonts/japan_gothic_p_32.u8g2` at 0x800000) | Flash a StackChan without building; browser (when a StackChan is connected) |

<a id="s10"></a>

### Flashing over USB (first time)

```sh
idf.py -p <PORT> flash
```

`<PORT>` is the ATOMS3R's serial port (`/dev/ttyACM0` etc. on Linux). The first time, this writes the app, the voice model (the default is the v5 pf female voice, female2pf; v5 has no voice value record), the dictionary and the speech recognition weights together. Later, when only the app has changed, `idf.py -p <PORT> app-flash` is enough. An update that changes the partition table, the voice or the format of the speech recognition weights (for example, moving to the pf voice, or moving to the WKH3 wake-word weights, which also moves the partition table) is the exception: `app-flash` is not enough and you need a full write (`idf.py -p <PORT> flash`). The speech recognition weights must pair with the app's quantization layout; otherwise the app refuses them at start-up and listening never begins (the current app can swap WKH3 weights of 17-21 outputs that fit the current `stt32w` partition without rebuilding the app; moving from an earlier fixed-output app or one that reads only up to WKH2 requires updating both app and weights, and when only the app is written, the browser's USB page also checks the pair with the weights left on the device, and stops without writing if they do not pair). If only the app is written to a device with an old partition table, the voice and the app's flags disagree, the boot log shows an error line ("声とアプリのフラグが食い違っている"), and the voice changes silently (the browser page refuses to write the app that way). A device whose partition table is not the current generation (the old one, the previous one, the DLS-234 one or the DLS-247 one) is moved to the current table by writing the whole image again (`idf.py flash`, or 「全体を書く」 on the browser's USB page). On the old, the previous and the DLS-234 generations the user dictionary that was already written does not survive that (its address changes), so write it again afterwards. From the DLS-247 generation to the current one, the user dictionary partition stays at the same position and size (0x795000, 0x6B000 = 438,272 B), so the user dictionary already written is kept and need not be written again (when the browser page writes to a device that had other firmware, it empties the regions not in the set, so that case is different; see 「全体を書く」 below).

When you move an older build directory to the width-256 pf v5 voice, spell out the voice model and the flags with `-D` (the model path, the decoder width `NONKI_DEC_HEAD` and the three flags; the firmware default for `NONKI_DEC_HEAD` is 256 and the bundled voices are width 256 too; configure stops if the widths do not match); that is the sure way. An existing build directory keeps the model (`NK_MODEL_BIN`) of its previous configure in the cache, and that value wins over the default. The older width-512 voices and the pre-pf voices are not in this repository, so without `-D` a build directory whose cache still holds one of them stops at configure with "model image is missing: ..." (pass a voice with `-D`, or recreate the build directory).

```sh
idf.py -DNK_MODEL_BIN="$PWD/../artifacts/tts-r256/female2pf-v5-r256-int8.bin" -DNONKI_DEC_HEAD=256 \
    -DNONKI_PHRASE_RULE_SBV2=0 -DNONKI_TAIL_PAUSE=0 -DNONKI_S_V=1.04f build
idf.py -p <PORT> flash
```

If you build without `-D` and the cache of an older build directory still holds exactly the old defaults (the path of the removed v2-excite voice with PHRASE=1 / TAIL=1 / S_V=1.0f), the build moves them to the new defaults (v5) and prints a warning (the v2-excite voice is no longer shipped, so there is no setting to keep using it).

To use the male voice (man6qx), specify its weights at build time (the v5 pf male voice, width 256).

```sh
idf.py -DNK_MODEL_BIN="$PWD/../artifacts/tts-r256/man6qx-v5-r256-int8.bin" \
    -DNONKI_PHRASE_RULE_SBV2=0 -DNONKI_TAIL_PAUSE=0 -DNONKI_S_V=1.04f build
idf.py -p <PORT> flash
```

The previous v2-excite voices (female2 / man2) are no longer shipped (their weights, bundles and voice value records were removed). The current copy (`firmware/third_party/sanoTTS-jp`, nonkiTTS-dev f624d1a) does not implement the SBV2 phrase-boundary rule (PHRASE_RULE_SBV2) that the v2-excite voices used, so configure stops on `-DNONKI_PHRASE_RULE_SBV2=1` (DLS-231). The build checks the voice and the flags against each other and stops with the fix if they disagree.

<a id="s11"></a>

#### User dictionary (optional)

Neither `idf.py flash` nor the prebuilt set writes the user dictionary (v5-20261129d, paired with the pf voices: a common word table plus English words; AI, どこから, 寒がり, 在り and 在る are in it too). To use it, write it separately (the partition is 438,272 B at 0x795000). It is 437,441 B with its SUD1 header, so it fits neither the 128 KB partition (0x7E0000) of the DLS-234 partition table nor the 64 KB partition (0x620000) of the previous one. The path of the file depends on where you run the command.

If you built and wrote with `idf.py flash`, run it in the `firmware` directory (in a shell where ESP-IDF's `export.sh` has been sourced).

```sh
cd firmware
python -m esptool --chip esp32s3 -p <PORT> write_flash 0x795000 data/sanotts/v5/userdict_v5_20261129d_region.bin
```

If you wrote the prebuilt set (`firmware/prebuilt/`), run it in the `firmware/prebuilt` directory (an environment with `pip install esptool`).

```sh
cd firmware/prebuilt
esptool.py --chip esp32s3 -p <PORT> write_flash 0x795000 ../data/sanotts/v5/userdict_v5_20261129d_region.bin
```

<a id="s12"></a>

### Flashing from the browser

You can flash the ATOMS3R from Chrome / Edge on a PC, over USB (Web Serial) or Bluetooth (Web Bluetooth); choose the route with the switch at the top of the page. No other server or online service is needed (only esptool-js, which the USB page loads, comes from the network). Over USB you can write the app, voice model, dictionary, user dictionary and wake word, and for an ATOMS3R that has never been flashed with this firmware (factory firmware or other firmware) or one with an earlier partition table you use 「全体を書く」 (write the whole image). Over Bluetooth you can write only the voice model and the dictionary (not the app, the partition table, the user dictionary or the wake word). The steps below are for USB; Bluetooth is described at the end, under "Flashing over Bluetooth".

The USB page opens with a guide: "1. connect the device over USB → 2. choose the language → 3. choose the voice → 4. choose the wake word → 5. write". When you connect, it shows the device family (ATOMS3R family / StackChan) and the device's current voice language. Choose the language, voice and wake word and press write: the page checks what differs from the device and writes only that (it decides whether the app, dictionary, voice, user dictionary, wake word or the whole image is needed). The individual sections in the steps below are folded under 「詳しい設定」 (advanced settings).

1. In the repository root, run the following and open http://localhost:8095/. Web Serial only works on HTTPS or localhost, so the page is served locally (if you do not want to clone, use "Using the public site" above).

   ```sh
   python3 tools/model_flasher_server.py
   ```

2. Click 「端末に USB で接続」 and pick the ATOMS3R's port. If other firmware is on it, the page shows 「端末に nonkiact2 のパーティション表がありません」 (the device has no nonkiact2 partition table), but stays connected. Go on to "Write the whole image" below.
3. Choose what to write.
   - Voice model (v5): click 「声の一覧を取得」 (get the voice list). The v5 pf voices in the repository (the width-256 female2pf and man6qx in `artifacts/tts-r256/`, shown as `female2pf-v5-r256` / `man6qx-v5-r256`) come first in the list. Choose one and click 「選んだ重みを取得」 (fetch the chosen weights). Before writing, the page checks that the flags match the weights' vocabulary (v5 weights have 58 vocabulary rows) and the flags of the app on the device (`256,1,0,0,1`). It also writes the voice value record (for v5, k=1 with no shaping and vnoise 0.03, which sounds the same as having no record), and the name shown on the device is `female2pf-v5-r256` / `man6qx-v5-r256`.
   - Voice model bundle ZIP: choose it with 「手元のモデル bundle（.zip）を選択」 (choose a local model bundle). A bare `.bin` cannot be chosen. If you need a v5 bundle as a ZIP (to choose with 「手元のモデル bundle」 or to hand to another PC), build it from the weights with `python3 tools/local_bundles.py <output directory>` (no ZIP is kept in the repository; the same weights always give the same bytes). The previous v2-excite bundles are no longer shipped.
   - Common dictionary (the main dictionary, 「共通辞書（本辞書）」): `firmware/data/sanotts/k1_dict_4mb.bin`
   - User dictionary (per voice): when you choose a v5 voice from the repository, its paired user dictionary (v5-20261129d, with English words; for the current partition table) is chosen too, in the 「ユーザー辞書（声ごと）」 box. It is written only when the check confirms that the common dictionary on the device is the one it was built with. To use one that is not paired with the voice, choose `firmware/data/sanotts/v5/userdict_v5_20261129d_region.bin` with 「手元のユーザー辞書の領域イメージ」 (the local region image picker; a spare route). It is not written if the device already has the same one.
   - App: `firmware/build/nonkiact2_sampler.bin` (if you built it)
4. Click 「照合」 (compare) to see what differs, then 「書き込む」 (write).

If writing is cut off, reconnect and start again from 「照合」. If the app no longer starts, you can rewrite it with "Write the whole image" below or with `idf.py -p <PORT> flash`.

<a id="s13"></a>

#### Flashing over Bluetooth

Choose 「Bluetooth（Web Bluetooth）」 with the switch at the top of the page (or open `http://localhost:8095/#ble`), click 「端末を探して接続」 (find and connect to the device), choose a voice from the voice list (the same list as over USB, with the v5 voices first) or a dictionary, then click 「端末の中身と照合」 (compare) and 「このモデルを書き込む」 (write this model). No USB cable is needed, but note the following.

- You can write the voice model (with its voice value record) or the dictionary, one at a time. You cannot write the app, the partition table or the user dictionary (the device's write port has only the voice model and dictionary regions). Write the user dictionary that goes with the v5 voice over USB.
- A device with an old partition table has no room for the v5 voice. Bluetooth cannot write the partition table, so the page refuses and says why. Use 「全体を書く」 on the USB page to move to the current table.
- There is one report of a device that stayed silent after a Bluetooth write, and the cause is not known yet. After writing, unplug and replug USB and power-cycle the device.

<a id="s14"></a>

#### Write the whole image (the same set as `idf.py flash`)

The page writes the files listed in `firmware/build/flasher_args.json` to the same addresses as `idf.py flash`. If you have not built (there is no `firmware/build/`), it uses the prebuilt `firmware/prebuilt/flasher_args.json`.

1. After connecting, click 「中継サーバの一式を取得」 under 「全体を書く（idf.py flash と同じ）」. The bootloader, partition table, app, voice model (v5 has no voice value record), dictionary and speech recognition weights appear in the list.
2. Click 「全体を書く」 and confirm with OK. It is about 8 MB in all, so it takes a few minutes. After writing, the page compares each region with the device, then resets the device.

The current contents are not saved, so you cannot go back to the original firmware. On an ATOMS3R that had other firmware, the settings regions not in the set (nvs, phy_init, userdict) are also erased. On an ATOMS3R that has had nonkiai (formerly nonkiact2) before, the settings (nvs) are kept. The user dictionary (userdict) is kept on a device with the current partition table or the DLS-247 one (same position and size), and is not kept on one with the old, the previous or the DLS-234 table (its address changes, so write it again afterwards).

<a id="s15"></a>

## Opening the settings page

On the public site, open https://kabayan.github.io/nonkiai/ in Chrome / Edge, click 「つなぐ」 (connect) and pick the ATOMS3R (device name `nonkiai`; earlier versions appear as `nonkiact2`, and a PC or phone that connected before may still show the cached old name) (Bluetooth). To serve it locally instead:

1. In the repository root, run `python3 tools/model_flasher_server.py`.
2. Open http://localhost:8095/index.html in Chrome / Edge, click 「つなぐ」 (connect) and pick the ATOMS3R (`nonkiai`) (Bluetooth).
