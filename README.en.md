# nonkiai

English | [日本語](README.md)

<a id="s1"></a>

nonkiai (Nonki-chan AI) is firmware for playing with plush toys and other toys by voice, using an M5Stack ATOMS3R (ESP32-S3) with an Atomic Voice Base or an M5Stack StackChan. Call it “Nonki-chan” or tap the device and it listens for what you want it to do, then answers aloud. Recognition and speech synthesis run on the device without a cloud service or a smartphone.

This repository is a snapshot synced from the development repository. It does not carry that history.

[Public site](https://kabayan.github.io/nonkiai/) · [Setup](guide/setup.en.md) · [Additional features](guide/features.en.md)

## Changelog

- 2026-12-13 [StopWatch support](guide/features.en.md#stopwatch): the same repository builds and flashes for the M5Stack StopWatch too. The screen rotates to follow the tilt of the device, the yellow button starts a conversation and the blue button mutes the microphone. Tap the screen and then swipe to change the volume and the brightness; shake or roll it hard and it reacts with surprise
- 2026-12-11 [Tells a story when you say "ohanashi"](#story): in plush mode, say "ohanashi" (story) and it tells a short story (for now, three short placeholder folk tales until the real stories are ready; Japanese and English). You can try them from the settings page without speaking. The bundled recognition model (Nonki-chan) now has 21 outputs, including "ohanashi"
- 2026-12-11 [Change speaking speed and pitch inside a sentence](guide/features.en.md#voicecmd): write a marker such as `###FH` at the start of a sentence (or after 「。」) and that utterance is spoken faster and higher (or slower and lower)
- 2026-12-11 [StackChan microphone sensitivity](guide/features.en.md#stackchan): the StackChan listening microphone sensitivity can be set in 7 steps from the settings page (default +14 dB)
- 2026-12-10 [English version](guide/features.en.md#english): a device flashed with the English voice speaks its replies, set phrases, weather and time, trivia and songs in English (the words you say to it stay Japanese). The web pages switch to English with the switch at the top right
- 2026-12-10 [Partition table change](guide/setup.en.md#s10): the app partition is larger and the voice partition is now sized for width-256 voices (the voice partition moved from 0x187000 to 0x1D7000). Update devices running an earlier version with 「全体を書く」 (write the whole image) or 「区画表の移行」 (partition table migration) on the flashing page
- 2026-12-09 [Five-step flashing guide](guide/setup.en.md#s12): on the USB flashing page you just choose "connect → language → voice → wake word → write", and it writes only what differs from the device
- 2026-12-08 [StackChan support](guide/features.en.md#stackchan): the same repository builds and flashes for the M5Stack StackChan too, with subtitles and head movement. The flashing and settings pages recognize which device is connected
- 2026-12-07 [Voice models are now two width-256 voices](#voices): the voice models in this public version are now just the pf voices female2pf (female, the default) and man6qx (male), both with a decoder output-head width of 256 (the male voice changes from man2pf to man6qx). The older width-512 voices are not included here, and the flashing page writes only width-256 voices
- 2026-12-05 [Recognizes "arigato" (thank you); BLE device name is now nonkiai](#features): plush mode now replies to "arigato" (20 outputs), the Bluetooth device name is now `nonkiai`, and one app can swap recognition models with different output counts (19-21 outputs)
- 2026-12-03 [It can sing now](#sing): call "Nonki-chan", then say "utatte" (sing), and it sings one song in its current voice. Three songs are built in, and you can add more from the settings page
- 2026-12-02 [Moving a servo (Nakayoshi! Robokko kit)](guide/features.en.md#servo): the settings page can now try servo angles and stop the blink motion so the horn can be attached (calibration)
- 2026-12-01 [SG90 servo option](guide/features.en.md#servo): the servo swings slowly while speaking and moves a little with each blink when idle
- 2026-12-01 [v5 pf voices by default](#voices): the default voice models are now female2pf and man2pf

<a id="features"></a>

## Usage

### Wake word

While the device is waiting, say “のんきちゃん” (Nonki-chan) or tap the device. Wait for the rising two-note cue and say one command. The listening window is up to 3 seconds. The device returns to waiting after handling the command or after 10 seconds without a recognition result.

### Recognition modes

Plush mode is the default and is for conversation, songs and stories. Toy mode accepts direction commands and sends infrared (IR) after the spoken direction reply finishes. Switch modes on [the settings page](guide/setup.en.md#s15).

### Recognized words

Say the words in Japanese even with the [English voice](guide/features.en.md#english). A dash marks a word outside that mode’s commands.

| Word | Plush mode | Toy mode |
|---|---|---|
| 前進 (zenshin) | — | Asks the toy to move forward, then sends forward over IR |
| 後退 (kotai) | — | Asks the toy to back up, then sends backward over IR |
| 右 (migi) | — | Asks the toy to turn right, then sends right over IR |
| 左 (hidari) | — | Asks the toy to turn left, then sends left over IR |
| 名前 (namae) | Introduces itself by its configured name | — |
| 天気 (tenki) | Reports the weather and temperatures for today and tomorrow, or says what it does not know yet | — |
| なんじ (nanji) | Tells the time, or says it does not know yet | — |
| 元気 (genki) | Replies with a line such as “I’m fine. How about you?” | — |
| ほめる (homeru) | Responds happily to praise | — |
| はい (hai) | Acknowledges a yes | — |
| いいえ (iie) | Acknowledges a no | — |
| おはよう (ohayou) | Returns a morning greeting | — |
| おやすみ (oyasumi) | Says good night | — |
| 上 (ue) | Raises the volume one step and announces it | — |
| 下 (shita) | Lowers the volume one step and announces it | — |
| 停止 (teishi) | — | Says “Stopping.” without sending IR |
| 開始 (kaishi) | — | Says “Let’s start!” without sending IR |
| 歌って (utatte) | [Sings a song](#sing) | — |
| ありがとう (arigatou) | Replies with a line such as “You’re welcome!” | — |
| おはなし (ohanashi) | [Tells a short story](#story) | — |

<a id="sing"></a>

### Singing

Call "Nonki-chan", wait for the cue sound, then say "utatte" (sing). It sings one song in its current voice. It says "I'll sing a song" (「歌を歌うね」), pauses, says the title, counts "3, 2, 1" and starts singing. No PC is needed.

- **Which song**: it picks from the three built-in songs (Jingle Bells, Donguri Korokoro, Haru yo Koi) and the songs you added. Ask again and it sings a different one.
- **Stopping**: press the screen button on the device while it is singing. It does not answer the wake word while singing.
- **English voice**: a device with the English voice sings three English songs (Jingle Bells, Twinkle Twinkle Little Star, Mary Had a Little Lamb). It does not sing a song whose language differs from the voice (write `lang=en` in songs you add in English; on a device with the English voice, the prompt on the settings page is for English songs).
- **Choosing, adding and removing songs**: use the 「歌」 (songs) section of the settings page (https://kabayan.github.io/nonkiai/settings.html ).
  - Pick a song in the list to have it sung.
  - Paste a song text (lyrics, pitch and length written note by note), try it, then save it to the device. Up to three songs can be added, and they survive power-off.
  - The same section shows a prompt you can copy to have a chat AI write a song text. Do not put in lyrics or melodies that are still under copyright.
  - Songs can be removed. A built-in song is only marked as "do not sing" and can be restored later. The last singable song cannot be removed.
- **[Flashing](guide/setup.en.md#s7)**: "utatte" is recognized by recognition models with 19 or more outputs (the bundled Nonki-chan WKH3 model has 21 outputs, including "arigato" and "ohanashi"). When updating from an earlier version, write the wake word (recognition model) together with the app (on a device with an earlier partition table, use 「全体を書く」 over USB to update everything together). The flashing page stops and tells you when the combination does not match.

<a id="story"></a>

### Telling stories

In plush mode, call "Nonki-chan", wait for the cue sound, then say "ohanashi" (story), and Nonki-chan tells a short story. For now these are placeholders until the real stories are ready: three short folk tales (The Three Little Pigs, The Tortoise and the Hare, The North Wind and the Sun), and it picks one different from the last. It says "Let's start a story", pauses, says the title, then tells the story a little slower (on StackChan the head sways during the title as it does for a song title, and moves as it does in a song during the story). A device with the English voice tells the same three stories in English. Toy mode does not react to "ohanashi".

- **Trying it without speaking**: on the settings page (https://kabayan.github.io/nonkiai/settings.html ), 「物語を試しに話す」 (try telling a story) lets you pick a story and have it told. It does not work with firmware older than 2026-12-11 (it says it could not send; write the latest firmware).
- **[Flashing](guide/setup.en.md#s7)**: "ohanashi" is recognized by the 21-output recognition model (the bundled Nonki-chan). When updating from an earlier version, write the wake word together with the app.
- Recognition of "ohanashi" is weaker than the other words (especially on StackChan). If it is not recognized, speak a little closer and more clearly, or on StackChan raise the microphone sensitivity ([Using StackChan](guide/features.en.md#stackchan)).

<a id="voices"></a>

## Voices

| Voice | Language | Gender | Default | Weights |
|---|---|---|---|---|
| `female2pf` | Japanese | Female | Yes | [`artifacts/tts-r256/female2pf-v5-r256-int8.bin`](artifacts/tts-r256/female2pf-v5-r256-int8.bin) |
| `man6qx` | Japanese | Male | — | [`artifacts/tts-r256/man6qx-v5-r256-int8.bin`](artifacts/tts-r256/man6qx-v5-r256-int8.bin) |
| `female2-en` | English | Female | — | [`artifacts/tts-en/female2-en-r256-int8.bin`](artifacts/tts-en/female2-en-r256-int8.bin) |
| `man2-en` | English | Male | — | [`artifacts/tts-en/man2-en-r256-int8.bin`](artifacts/tts-en/man2-en-r256-int8.bin) |

You can change voices on the [flashing page](guide/setup.en.md#s12).

## Audio samples

### Japanese

| Voice | Text | Audio |
|---|---|---|
| `female2pf` | こんにちは、のんきちゃんだよ。 | [Listen](https://kabayan.github.io/nonkiai/samples/female2pf-1.mp3) |
| `female2pf` | 今日の東京は晴れ、最高気温は十八度だよ。 | [Listen](https://kabayan.github.io/nonkiai/samples/female2pf-2.mp3) |
| `female2pf` | むかしむかし、さんびきのこぶたが、おうちをたてました。 | [Listen](https://kabayan.github.io/nonkiai/samples/female2pf-3.mp3) |
| `man6qx` | こんにちは、のんきちゃんだよ。 | [Listen](https://kabayan.github.io/nonkiai/samples/man6qx-1.mp3) |
| `man6qx` | 今日の東京は晴れ、最高気温は十八度だよ。 | [Listen](https://kabayan.github.io/nonkiai/samples/man6qx-2.mp3) |
| `man6qx` | むかしむかし、さんびきのこぶたが、おうちをたてました。 | [Listen](https://kabayan.github.io/nonkiai/samples/man6qx-3.mp3) |

### English

| Voice | Text | Audio |
|---|---|---|
| `female2-en` | Hi, I'm Nonki-chan. | [Listen](https://kabayan.github.io/nonkiai/samples/female2-en-1.mp3) |
| `female2-en` | Once upon a time, three little pigs built their houses. | [Listen](https://kabayan.github.io/nonkiai/samples/female2-en-2.mp3) |
| `man2-en` | Hi, I'm Nonki-chan. | [Listen](https://kabayan.github.io/nonkiai/samples/man2-en-1.mp3) |
| `man2-en` | Once upon a time, three little pigs built their houses. | [Listen](https://kabayan.github.io/nonkiai/samples/man2-en-2.mp3) |

<a id="s4"></a>

Demo video: coming soon.

<a id="s3"></a>

## Architecture

```mermaid
flowchart LR
    MIC["Microphone"] --> KWS["On-device wake word and intent recognition · nonkiKWS"]
    KWS --> APP["App · modes, replies, songs and stories"]
    APP --> TTS["Speech synthesis · nonkiTTS v5 (derived from sanoTTS-jp) and kanji dictionary"] --> SPK["Speaker"]
    IMU["IMU · tap"] --> APP
    APP --> OUT["Infrared / servo / StackChan subtitles and head movement"]

    subgraph PC["PC browser"]
        SETTINGS["Settings · Web Bluetooth"]
        FLASH["Flashing · Web Serial / Web Bluetooth"]
    end
    SETTINGS <--> APP
    FLASH --> DATA["App, models and dictionaries"]
```

| Item | Details |
|---|---|
| Hardware | M5Stack ATOMS3R (ESP32-S3) with Atomic Voice Base, or M5Stack StackChan (16 MB flash), or M5Stack StopWatch (16 MB flash; [build and flash it](guide/features.en.md#stopwatch)); USB-C cable |
| Firmware | ESP-IDF 5.4.4 (`firmware/dependencies.lock`), M5Unified, esp-dsp |
| Speech recognition | nonkiKWS (formerly stt32; source copy in `firmware/third_party/stt32` and weights in `firmware/data/stt32` included) |
| Speech synthesis | A copy of nonkiTTS (derived from sanoTTS-jp; `firmware/third_party/sanoTTS-jp`) and a kanji dictionary (derived from NAIST-JDIC) |
| Web pages | HTML / JavaScript (Web Bluetooth, Web Serial, esptool-js) |
| Relay server | Python 3 (`tools/model_flasher_server.py`) |
| Public site | GitHub Pages (`docs/`: the pages, and `api/`, the relay server's responses written out as static files) |
| Browser | Chrome / Edge |

The weather is fetched from [Open-Meteo](https://open-meteo.com/) by the browser that opens the page. No API key is needed.

All models together take about 6 MB (recognition about 1.6 MB, speech synthesis about 1.6 MB, reading dictionary about 3.0 MB; all INT8). They live in the microcontroller's flash memory.

See [Setup](guide/setup.en.md) for the browser pages and [Additional features](guide/features.en.md) for StackChan, StopWatch, servo and speed and pitch controls.

<a id="s17"></a>

## License

The root `LICENSE` (MIT) covers only the original code in this repository. Bundled material follows its own license.

| What | License |
|---|---|
| Original code | MIT (`LICENSE`) |
| v5 pf voices female2pf-v5-r256 / man6qx-v5-r256 (`artifacts/tts-r256/*-int8.bin`, width 256) | MIT (`artifacts/tts-r256/LICENSE`). Attribution and use restrictions are in `artifacts/tts-r256/NOTICE.md` |
| English voice female2-en-r256 (`artifacts/tts-en/female2-en-r256-int8.bin`, width 256) | MIT (`artifacts/tts-en/LICENSE`). Training material and use restrictions are in `artifacts/tts-en/NOTICE.md` |
| English voice man2-en-r256 (`artifacts/tts-en/man2-en-r256-int8.bin`, width 256) | MIT (`artifacts/tts-en/LICENSE`). Training material and use restrictions are in `artifacts/tts-en/NOTICE.md` |
| English dictionary and letter-to-sound model (`firmware/data/sanotts/en/en_dict.bin`, `en_g2p.bin`) | A dictionary built from the CMU Pronouncing Dictionary (BSD-style) and the g2p_en weights (Apache-2.0) converted to int8. See `firmware/data/sanotts/en/NOTICE.md` |
| User dictionary v5-20261129d (`firmware/data/sanotts/v5/userdict_v5_20261129d*.bin`) | Word lists built with CEFR-J Wordlist 1.5 (attribution required), kanalizer (MIT) and the CMU Pronouncing Dictionary (BSD-style). See `firmware/data/sanotts/v5/NOTICE.md` |
| Copy of the nonkiKWS (formerly stt32) speech recognition source and its weights (`firmware/third_party/stt32`, `firmware/data/stt32`) | Apache-2.0 (Copyright 2026 adlib ltd.). Third-party notices are in `firmware/third_party/stt32/firmware/components/nonkikws_wakehubert/NOTICE` and `firmware/third_party/stt32/firmware/components/nonkikws/NOTICE` |
| Kanji dictionary `k1_dict_4mb.bin` | Derived from NAIST-JDIC (modified BSD, `firmware/data/sanotts/COPYING.naist-jdic`) |
| Copy of the sanoTTS-jp source | `LICENSE` / `NOTICE.md` in `firmware/third_party/sanoTTS-jp` |
| Copy of the x-io Fusion orientation filter | MIT (`firmware/third_party/Fusion/LICENSE.md`) |
| Code derived from Open JTalk | Each `COPYING` / `LICENSE.open_jtalk` |

The v5 pf voices female2pf-v5-r256 / man6qx-v5-r256 were retrained from the original nonkiTTS voice runs with only the decoder output-head width changed to 256 (the original of female2pf is the same run as the nonkiTTS public release, https://github.com/kabayan/nonkiTTS, `release.json` v5-20261130-01; the training audio and sentences are the same as the originals; details are in `artifacts/tts-r256/NOTICE.md`).

1. The training audio was generated with Irodori-TTS v4.1 Small (Aratako/Irodori-TTS-v4.1-Small, MIT). No recordings of real people were used (the speaker data of man6qx was also created with Irodori-TTS, as declared by the author; the server log names the model used for man6qx as Irodori-TTS-v4.1-Small-MF, and whether it is the same weights as Aratako/Irodori-TTS-v4.1-Small has not been verified; see `artifacts/tts-r256/NOTICE.md` §5). The sentences come from ROHAN4600 (CC0-1.0), the ITA corpus (public domain / Unlicense), the AICA corpus (CC0-1.0) and the COEIROINK corpus (public domain / Unlicense) (the sentences of man6qx were chosen from a sentence set built from these four corpora, the only ones the training tool can load).
2. From that audio only, the voice models were trained with the nonkiTTS v5 pipeline, rebuilt with sanoTTS-jp as a reference. No teacher data, labels or weights derived from the Tsukuyomi-chan corpus were used for female2pf.
3. Following the Ethical Restrictions in the Irodori-TTS model card, users of these voices are asked not to impersonate anyone's voice without their explicit consent, and not to use the speech to mislead others or spread misinformation (full text in `artifacts/tts-r256/NOTICE.md`).

The English voice female2-en-r256 was trained on English speech in the same voice as the Japanese voice female2. The sentences come from Common Voice (CC0). The teacher audio was made by turning female2's Japanese reference audio into an English reference with Chatterbox (MIT), cleaning it with resemble-enhance (MIT), and reading the sentences from that reference with Qwen3-TTS (Apache-2.0). No recordings of real people were used. Details are in `artifacts/tts-en/NOTICE.md`.

The English voice man2-en-r256 uses Common Voice sentences (CC0). Its English reference was generated from the Japanese man2 reference with multilingual Chatterbox (MIT) and cleaned with resemble-enhance (MIT). Qwen3-TTS (Apache-2.0) read the training sentences using that reference. The Japanese man2 voice was trained on Irodori-TTS readings of CC0, public-domain and Unlicense texts. See `artifacts/tts-en/NOTICE.md` for provenance.
