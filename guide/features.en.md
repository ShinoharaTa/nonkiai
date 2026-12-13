# Additional features

[Back to README](../README.en.md) | [日本語](features.md)

<a id="stackchan"></a>

## Using StackChan

The firmware in this repository also runs on the M5Stack StackChan (16 MB flash). Listening, replies, singing and stories work the same as on the ATOMS3R; StackChan adds the following.

- **Subtitles**: the sentence being spoken and the lyrics being sung appear on one line under the face. Turn speech and song subtitles on and off separately in 「字幕」 (subtitles) on the settings page.
- **Head movement**: it moves its head while speaking and in time with songs, and reacts when you touch its head. The 「サーボ」 (servo) switch on the Nonki-chan page stops the head.
- **Microphone sensitivity**: 「マイクの感度」 (microphone sensitivity) on the settings page sets the listening microphone sensitivity in 7 steps (+0 to +18.5 dB; default +14 dB). Higher makes quiet or distant voices easier to recognize, but too high makes loud voices clip and be misrecognized.

To flash, connect the StackChan to the flashing page (USB): the page recognizes the device and uses the StackChan set (`firmware/prebuilt-stackchan/`). It refuses to write an app built for another device (an app for another device does not boot on it). With esptool, run `esptool.py --chip esp32s3 -p <PORT> write_flash @flash_args` in `firmware/prebuilt-stackchan/`.

<a id="stopwatch"></a>

## Using StopWatch

The firmware in this repository also runs on the M5Stack StopWatch (SKU C152: ESP32-S3R8, 16 MB flash, 1.75 inch round display). No Voice Base is needed (it uses the built-in speaker and microphone). Listening, replies, singing and stories work the same as on the ATOMS3R; these things differ on the StopWatch.

- **Screen orientation**: hand-held (buttons at the top), hanging from your neck or a bag by the strap (buttons at the bottom), or any tilt in between: the face, the orb and the marks rotate with the tilt of the device so they stay upright. Small swings (within 12°) do not rotate it, and lying flat it keeps the last orientation. It does not rotate while speaking; it catches up after the speech ends.
- **Yellow button (KEY A)**: a short press starts a conversation (the same as calling "Nonki-chan": it listens after the cue sound). A press while it is speaking or singing stops that voice. A long press switches between the face and the orb.
- **Microphone mute**: each short press of the blue button (KEY B) turns it on and off. While it is on, the device does not wait for the wake word and keeps the microphone closed. Speech and cue sounds still play. A conversation started with the yellow button listens just that once, so it works while muted too. While muted, a crossed-out microphone mark is shown below the face and the outer edge of the screen glows faintly red. The state survives power-off.
- **Listening mark**: while it listens after the cue sound, green arcs appear at the left and right edges of the face (with the orb display, the orb turns green instead).
- **Touching the screen**: a touch while it is speaking or singing stops that voice. Otherwise, one tap shows the volume and brightness controls (a volume arc to the right of the face and a brightness arc above it). Only while they are shown, swiping up or down changes the volume and swiping left or right changes the brightness (a swipe without the tap changes nothing). Up, down, left and right follow the orientation you see. The screen never turns fully off at the darkest setting. Tap once more, or leave it untouched for 4 seconds, to close the controls. The values survive power-off.
- **No motion gestures**: reactions to tapping, nodding, rocking or laying it down (tap once to talk, putting it to sleep, the compatibility quiz and so on) are not available on the StopWatch, because carrying it on a strap would trigger them just by walking. It never falls asleep either. To talk to it, call it or press the yellow button.
- **Surprise**: shake or bump it hard (about 2.5 g or more), or spin or roll it (faster than one turn in about 1.3 seconds), and it reacts with one of five surprised lines such as "Whoa!". It does not react while it is speaking or listening.
- **Not available**: infrared output (the infrared part of toy mode) and the servo are not available (on the StopWatch those pins are used by internal wiring and a button). The spoken replies of toy mode still work.

To flash, build it and use `idf.py` ([Setup](setup.en.md#s6)). There is no prebuilt set and no StopWatch guide on the flashing page (USB) yet. The settings page (Bluetooth) works as it is.

<a id="english"></a>

## Using it in English

A device carries one language, Japanese or English. The app is shared; the language is decided by the voice model and dictionary you flash.

- **Flashing**: in the guide on the flashing page (USB), choose English as the language, choose female2 (EN) or man2 (EN), and write. The English voice is written together with its matching English dictionary (a dictionary and reading rules). The Bluetooth page cannot write the English voice or the English dictionary (use the USB page).
- **Speaking**: it speaks replies, set phrases (fillers, trivia, reactions), the weather and time, the startup greeting and stories in English, and sings English songs.
- **The words you say to it stay Japanese** (the wake word "Nonki-chan" and words such as "mae" (forward) and "ohanashi").
- **Web pages**: every page switches to English with the switch at the top right (the browser remembers it). If you have not chosen, connecting to a device with the English voice switches the page to English on the spot.

<a id="servo"></a>

## Moving a servo (Nakayoshi! Robokko kit)

An SG90 servo on the Grove port can swing slowly left and right while the device is speaking. The range of motion and the horn position were taken from a study of the [Nakayoshi! Robokko kit](https://github.com/hayakawagomichan/robokko) (a palm-sized robot kit that shows a face on the ATOM S3R and moves with an SG90 servo; its program, build guide and 3D-print data are public). No Robokko source code or firmware is used; nonkiai's servo control is its own.

- **Wiring**: the same as section 5 of the Robokko kit (Grove yellow = G2 is the signal, red = 5V, black = GND; white = G1 is unused). SG90 wire colors differ between products, so check the spec of the one you bought.
- **Enabling**: turn on 「サーボ（SG90）」 on the main page (https://kabayan.github.io/nonkiai/ ). It is off by default, and while off nothing is output on the Grove port. It shares the port (G2) with the external IR unit, so only one of the two can be used.
- **Motion**: at power-on it moves to the initial position (65°), swings slowly between 20° and 65° only while speaking, and stops where it is when speech ends. When idle it moves 8° with each blink of the face.
- **Attaching the horn / calibration**: on the settings page (https://kabayan.github.io/nonkiai/settings.html ), in the servo card, uncheck 「何もしていないとき瞬きに合わせて動く」 (move with the blink when idle), send an angle (20–65°) and attach the horn while it holds still. The Robokko kit attaches the horn at 20° (the position the kit moves to on a double click). Check the box again when done.

nonkiai stacks the Atomic Voice Base under the ATOMS3R. The stacked unit, Voice Base included, fits the kit's 3D-printed parts (a hole was made in the part for USB power).

<a id="voicecmd"></a>

## Changing speed and pitch inside a sentence

At the start of a sentence you have the device speak (「好きな文を試しに話す」 on the settings page, the per-action speech texts, or `say` on the serial port), or at the start of a segment after 「。」, write `###<speed><pitch>`. From there to the end of the utterance, it speaks with that speed and pitch. The next utterance is back to normal.

| Marker | Meaning |
|---|---|
| Speed `F` / `N` / `S` | 1.2x / 1.0x / 0.8x the speed saved on the settings page |
| Pitch `H` / `N` / `L` | 3 semitones up / unchanged / 3 semitones down |

Example: `###FHやったね！###SLでも、つかれたなあ。` (the first half fast and high, the second half slow and low). Use capital letters only. A segment with a malformed `###…` is not spoken. It has no effect on singing. A voice without the value needed to convert pitch (the bundled voices and the English voice have it) speaks without changing pitch.
