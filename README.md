# nonkiai

[English](README.en.md) | 日本語

<a id="s1"></a>

nonkiai（のんきちゃんai）は、M5Stack ATOMS3R（ESP32-S3）と Atomic Voice Base、または M5Stack の StackChan だけで、ぬいぐるみやおもちゃを声で遊べるようにするファームウェアです。「のんきちゃん」と呼ぶか本体をたたくと、何をしてほしいかを聞きとり、声で返事をします。聞きとりも音声合成もマイコンの中で動くので、クラウドやスマホにつなぐ必要はありません。

このリポジトリは、開発用のリポジトリから同期したスナップショットです。履歴は持ちません。

[公開ページ](https://kabayan.github.io/nonkiai/) · [導入と設定](guide/setup.md) · [追加の使い方](guide/features.md)

## 更新履歴

- 2026-12-13 [StopWatch に対応](guide/features.md#stopwatch): 同じリポジトリで M5Stack の StopWatch 向けにもビルド・書き込みできます。画面は本体の傾きに合わせて回り、黄色いボタンで対話を始め、青いボタンでマイクをミュートできます。画面をタップしてからのスワイプで音量と明るさを変えられ、強く振る・転がすと驚きます
- 2026-12-11 [「おはなし」で物語を話す](#story): ぬいぐるみモードで「おはなし」と言うと、短い物語を話します（今は本番の物語ができるまでのダミーの昔話 3 話。日本語・英語）。設定の画面から聞きとりなしで試せます。同梱の聞きとりのモデル（のんきちゃん）は「おはなし」の入った 21 出力になりました
- 2026-12-11 [文の中で話す速さ・高さを変える](guide/features.md#voicecmd): 話させる文の頭か「。」の後に `###FH` のように書くと、その発話だけ速く・高く（遅く・低く）話します
- 2026-12-11 [StackChan のマイクの感度](guide/features.md#stackchan): StackChan の聞きとりのマイクの感度を、設定の画面から 7 段で変えられます（既定は +14 dB）
- 2026-12-10 [英語版](guide/features.md#english): 英語の声を書いた端末は、返事・決まり文句・天気と時刻・豆知識・歌を英語で話します（話しかける言葉は日本語のまま）。画面は右上の切り替えで英語になります
- 2026-12-10 [区画表の変更](guide/setup.md#s10): アプリの区画を広げ、声の区画を幅 256 の声の大きさにしました（声の区画の番地が 0x187000 から 0x1D7000 に動きました）。前の版の端末は、書き込みの画面の「全体を書く」か「区画表の移行」で更新してください
- 2026-12-09 [書き込みの画面を 5 段の案内に](guide/setup.md#s12): USB の書き込みの画面は「つなぐ → 言語 → 声 → 起動語 → 書く」の順に選ぶだけで、端末の今の中身と違うものだけを書きます
- 2026-12-08 [StackChan に対応](guide/features.md#stackchan): 同じリポジトリで M5Stack の StackChan 向けにもビルド・書き込みでき、字幕・首の動きを持ちます。書き込みの画面と設定の画面は、つないだ機種を見分けます
- 2026-12-07 [声のモデルを幅 256 の 2 つに](#voices): 公開版の声のモデルは、復号器の頭の幅が 256 の pf の声 female2pf（女声。既定）と man6qx（男声）の 2 つだけになりました（男声は man2pf から man6qx に替わりました）。幅 512 の旧い声は、公開版には入れません。書き込みの画面が書けるのも、幅 256 の声だけです
- 2026-12-05 [「ありがとう」の聞きとり・端末名を nonkiai に](#features): ぬいぐるみモードで「ありがとう」に返事をするようになり（20 出力）、Bluetooth で探したときの端末の名前を `nonkiai` にしました。1 本のアプリのまま出力数の違う聞きとりモデル（19〜21 出力）を差し替えられるようになりました
- 2026-12-03 [歌がうたえるようになりました](#sing): 「のんきちゃん」と呼んでから「歌って」と言うと、今の声で 1 曲歌います。曲は初めから 3 曲入っていて、設定の画面から足せます
- 2026-12-02 [サーボで動かす（なかよし！ロボっこキット対応）](guide/features.md#servo): 設定の画面でサーボの角度を試し、瞬きの動きを止めてホーンを取り付けられるようにしました（キャリブレーション）
- 2026-12-01 [サーボ（SG90）のオプション](guide/features.md#servo): 話している間だけゆっくり左右に動き、何もしていないときは瞬きに合わせて少し動きます
- 2026-12-01 [v5 の pf の声を既定に](#voices): 声のモデルの既定を female2pf・man2pf にしました

<a id="features"></a>

## 使い方

### 起動語（ウェイクワード）

待ち受けの間に「のんきちゃん」と呼ぶか、本体をたたきます。高くなる 2 音の合図が鳴ったら、言葉を 1 つ話します。言葉を聞く区間は最長 3 秒です。返事などの動作が終わるか、聞きとりの結果が来ないまま 10 秒たつと、待ち受けに戻ります。

### 認識モード

既定のぬいぐるみモードでは、おしゃべりや歌、物語を楽しめます。おもちゃモードでは、方向の指示に声で返事をしてから赤外線（IR）を送ります。モードは[設定の画面](guide/setup.md#s15)で切り替えます。

### 認識の言葉

[英語の声](guide/features.md#english)でも、話しかける言葉は日本語です。「—」は、そのモードの聞きとりの対象に入らない言葉です。

| 言葉 | ぬいぐるみモードでの反応 | おもちゃモードでの反応 |
|---|---|---|
| 前進 | — | 「まえにすすんで！」などと話し、前進の赤外線を送ります |
| 後退 | — | 「うしろにさがって！」などと話し、後退の赤外線を送ります |
| 右 | — | 「みぎにまわって！」などと話し、右の赤外線を送ります |
| 左 | — | 「ひだりにまわって！」などと話し、左の赤外線を送ります |
| 名前 | 設定した名前で自己紹介します | — |
| 天気 | 今日とあしたの天気と気温を話します。まだ届いていなければ、わからないと答えます | — |
| なんじ | 時刻を話します。まだ設定されていなければ、わからないと答えます | — |
| 元気 | 「元気だよ、きみはどうかな？」などと答えます | — |
| ほめる | ほめられてうれしい気持ちを話します | — |
| はい | 「うん、わかったよ」などと答えます | — |
| いいえ | 「そっか、わかったよ」などと答えます | — |
| おはよう | 朝のあいさつを返します | — |
| おやすみ | おやすみのあいさつを返します | — |
| 上 | 音量を 1 段上げて、音量を話します | — |
| 下 | 音量を 1 段下げて、音量を話します | — |
| 停止 | — | 「とまるよ」と答えます（赤外線は送りません） |
| 開始 | — | 「はじめよう！」と答えます（赤外線は送りません） |
| 歌って | [1 曲歌います](#sing) | — |
| ありがとう | 「どういたしまして！」などと答えます | — |
| おはなし | [短い物語を話します](#story) | — |

<a id="sing"></a>

### 歌をうたう

「のんきちゃん」と呼んで合図の音が鳴ったあと、「歌って」と言うと、のんきちゃんが今の声で 1 曲歌います。「歌を歌うね」と言って少し間をおき、曲名を言って「3、2、1」と数えてから歌い出します。PC はつながなくてかまいません。

- **歌う曲**: 初めから入っている 3 曲（ジングルベル・どんぐりころころ・春よ来い）と、足した曲の中から選ばれます。続けて頼むと、前と違う曲を歌います。
- **止める**: 歌の最中に本体の画面ボタンを押すと止まります。歌っている間は、呼びかけには答えません。
- **英語の声**: 英語の声を書いた端末は、英語の 3 曲（Jingle Bells・Twinkle Twinkle Little Star・Mary Had a Little Lamb）を歌います。曲と声の言語が違うと歌いません（足す曲は、英語なら `lang=en` を書きます。設定の画面のプロンプトが英語の声の端末では英語の曲用になります）。
- **曲を選ぶ・足す・消す**: 設定の画面（https://kabayan.github.io/nonkiai/settings.html ）の「歌」の欄でできます。
  - 一覧の曲を選んで歌わせられます。
  - 曲のテキスト（歌詞・音の高さ・長さを 1 音ずつ書いたもの）を貼ると、試しに歌わせてから本体に保存できます。足せるのは 3 曲までで、電源を切っても残ります。
  - 同じ欄に、曲のテキストを対話型の AI に作らせるためのプロンプトがあり、コピーして使えます。著作権の保護期間の中にある歌詞や旋律は入れないでください。
  - 曲は消せます。初めから入っている曲は「歌わない」ようにするだけで、あとで戻せます。歌える曲が 1 曲だけのときは消せません。
- **[書き込み](guide/setup.md#s7)**: 「歌って」が聞きとれるのは、19 出力以上の聞きとりのモデルです（同梱ののんきちゃんは「ありがとう」「おはなし」も入った 21 出力の WKH3）。前の版から更新するときは、アプリと一緒に起動語（聞きとりのモデル）も書いてください（区画表が前の世代の端末は、USB の「全体を書く」でまとめて更新します）。書き込みの画面は、組み合わせが合わないときは止めて案内します。

<a id="story"></a>

### 物語を話す

ぬいぐるみモードで「のんきちゃん」と呼んで合図の音が鳴ったあと、「おはなし」と言うと、のんきちゃんが短い物語を話します。今は本番の物語ができるまでのダミーで、昔話を短くした 3 話（3 びきのこぶた・うさぎとかめ・きたかぜとたいよう）から、前と違う話を選びます。「お話を始めるね」と言って少し間をおき、題名を言ってから、ゆっくりめの速さで話します（StackChan では、題名の間は歌の曲名と同じように首を揺らし、お話の間は歌と同じ首の動きをします）。英語の声の端末は、同じ 3 話を英語で話します。おもちゃモードでは物語に反応しません。

- **聞きとりなしで試す**: 設定の画面（https://kabayan.github.io/nonkiai/settings.html ）の「物語を試しに話す」で、話を選んで話させられます。この欄は 2026-12-11 より前のファームでは使えません（「送れませんでした」と出ます。新しいファームを書いてください）。
- **[書き込み](guide/setup.md#s7)**: 「おはなし」が聞きとれるのは、21 出力の聞きとりのモデル（同梱ののんきちゃん）です。前の版から更新するときは、アプリと一緒に起動語も書いてください。
- 「おはなし」の聞きとりは、ほかの言葉より弱めです（特に StackChan）。聞きとれないときは、少し近くではっきり言うか、StackChan ならマイクの感度を上げてください（[StackChan で使う](guide/features.md#stackchan)）。

<a id="voices"></a>

## 声の種類

| 声の名前 | 言語 | 性別 | 既定か | 重みのファイル |
|---|---|---|---|---|
| `female2pf` | 日本語 | 女声 | はい | [`artifacts/tts-r256/female2pf-v5-r256-int8.bin`](artifacts/tts-r256/female2pf-v5-r256-int8.bin) |
| `man6qx` | 日本語 | 男声 | — | [`artifacts/tts-r256/man6qx-v5-r256-int8.bin`](artifacts/tts-r256/man6qx-v5-r256-int8.bin) |
| `female2-en` | 英語 | 女声 | — | [`artifacts/tts-en/female2-en-r256-int8.bin`](artifacts/tts-en/female2-en-r256-int8.bin) |
| `man2-en` | 英語 | 男声 | — | [`artifacts/tts-en/man2-en-r256-int8.bin`](artifacts/tts-en/man2-en-r256-int8.bin) |

声は[書き込みの画面](guide/setup.md#s12)で替えられます。

## サンプル音声

### 日本語

| 声の名前 | 文 | 音声 |
|---|---|---|
| `female2pf` | こんにちは、のんきちゃんだよ。 | [聞く](https://kabayan.github.io/nonkiai/samples/female2pf-1.mp3) |
| `female2pf` | 今日の東京は晴れ、最高気温は十八度だよ。 | [聞く](https://kabayan.github.io/nonkiai/samples/female2pf-2.mp3) |
| `female2pf` | むかしむかし、さんびきのこぶたが、おうちをたてました。 | [聞く](https://kabayan.github.io/nonkiai/samples/female2pf-3.mp3) |
| `man6qx` | こんにちは、のんきちゃんだよ。 | [聞く](https://kabayan.github.io/nonkiai/samples/man6qx-1.mp3) |
| `man6qx` | 今日の東京は晴れ、最高気温は十八度だよ。 | [聞く](https://kabayan.github.io/nonkiai/samples/man6qx-2.mp3) |
| `man6qx` | むかしむかし、さんびきのこぶたが、おうちをたてました。 | [聞く](https://kabayan.github.io/nonkiai/samples/man6qx-3.mp3) |

### 英語

| 声の名前 | 文 | 音声 |
|---|---|---|
| `female2-en` | Hi, I'm Nonki-chan. | [聞く](https://kabayan.github.io/nonkiai/samples/female2-en-1.mp3) |
| `female2-en` | Once upon a time, three little pigs built their houses. | [聞く](https://kabayan.github.io/nonkiai/samples/female2-en-2.mp3) |
| `man2-en` | Hi, I'm Nonki-chan. | [聞く](https://kabayan.github.io/nonkiai/samples/man2-en-1.mp3) |
| `man2-en` | Once upon a time, three little pigs built their houses. | [聞く](https://kabayan.github.io/nonkiai/samples/man2-en-2.mp3) |

<a id="s4"></a>

デモ動画: 準備中

<a id="s3"></a>

## アーキテクチャー

```mermaid
flowchart LR
    MIC["マイク"] --> KWS["端末の中で起動語と意図の聞きとり · nonkiKWS"]
    KWS --> APP["アプリ · モード、返事の選択、歌、物語"]
    APP --> TTS["音声合成 · nonkiTTS v5（sanoTTS-jp から派生）と漢字の辞書"] --> SPK["スピーカー"]
    IMU["IMU · たたく"] --> APP
    APP --> OUT["赤外線 / サーボ / StackChan の字幕と首の動き"]

    subgraph PC["PC のブラウザ"]
        SETTINGS["設定 · Web Bluetooth"]
        FLASH["書き込み · Web Serial / Web Bluetooth"]
    end
    SETTINGS <--> APP
    FLASH --> DATA["アプリ・モデル・辞書"]
```

| 項目 | 内容 |
|---|---|
| ハードウェア | M5Stack ATOMS3R（ESP32-S3）と Atomic Voice Base、または M5Stack の StackChan（16 MB のフラッシュ）、または M5Stack の StopWatch（16 MB のフラッシュ。[ビルドして書きます](guide/features.md#stopwatch)）。USB-C ケーブル |
| ファームウェア | ESP-IDF 5.4.4（`firmware/dependencies.lock`）、M5Unified、esp-dsp |
| 聞きとり | nonkiKWS（旧 stt32。ソースの写し `firmware/third_party/stt32` と重み `firmware/data/stt32` を同梱） |
| 音声合成 | nonkiTTS（sanoTTS-jp から派生）の写し（`firmware/third_party/sanoTTS-jp`）と、漢字の辞書（NAIST-JDIC の派生） |
| 画面 | HTML / JavaScript（Web Bluetooth・Web Serial、esptool-js） |
| 中継サーバ | Python 3（`tools/model_flasher_server.py`） |
| 公開ページ | GitHub Pages（`docs/`。画面と、中継サーバの応答を静的なファイルに書き出した `api/`） |
| ブラウザ | Chrome / Edge |

天気は [Open-Meteo](https://open-meteo.com/) から、画面を開いたブラウザが取得します。API キーは要りません。

モデルの大きさは、すべて合わせて約 6 MB です（聞きとり 約 1.6 MB、音声合成 約 1.6 MB、読みの辞書 約 3.0 MB。いずれも INT8）。マイコンのフラッシュメモリに入っています。

ブラウザの画面は[導入と設定](guide/setup.md)、StackChan・StopWatch・サーボ・発話の速さと高さは[追加の使い方](guide/features.md)を見てください。

<a id="s17"></a>

## ライセンス

ルートの `LICENSE`（MIT）がかかるのは、このリポジトリの自作のコードだけです。同梱物はそれぞれのライセンスに従います。

| 対象 | ライセンス |
|---|---|
| 自作のコード | MIT（`LICENSE`） |
| v5 の pf の声 female2pf-v5-r256 / man6qx-v5-r256（`artifacts/tts-r256/*-int8.bin`。幅 256） | MIT（`artifacts/tts-r256/LICENSE`）。帰属と利用の制限は `artifacts/tts-r256/NOTICE.md` |
| 英語の声 female2-en-r256（`artifacts/tts-en/female2-en-r256-int8.bin`。幅 256） | MIT（`artifacts/tts-en/LICENSE`）。学習の素材と利用の制限は `artifacts/tts-en/NOTICE.md` |
| 英語の声 man2-en-r256（`artifacts/tts-en/man2-en-r256-int8.bin`。幅 256） | MIT（`artifacts/tts-en/LICENSE`）。学習の素材と利用の制限は `artifacts/tts-en/NOTICE.md` |
| 英語の辞書と読みの規則（`firmware/data/sanotts/en/en_dict.bin`・`en_g2p.bin`） | CMU Pronouncing Dictionary（BSD 型）から組んだ辞書と、g2p_en（Apache-2.0）の重みを int8 にしたもの。`firmware/data/sanotts/en/NOTICE.md` |
| ユーザー辞書 v5-20261129d（`firmware/data/sanotts/v5/userdict_v5_20261129d*.bin`） | CEFR-J Wordlist 1.5（出典の明記が必要）・kanalizer（MIT）・CMU Pronouncing Dictionary（BSD 型）を使って作った語表。`firmware/data/sanotts/v5/NOTICE.md` |
| 音声認識 nonkiKWS（旧 stt32）のソースの写しと重み（`firmware/third_party/stt32`・`firmware/data/stt32`） | Apache-2.0（Copyright 2026 adlib ltd.）。第三者の表記は `firmware/third_party/stt32/firmware/components/nonkikws_wakehubert/NOTICE`・`firmware/third_party/stt32/firmware/components/nonkikws/NOTICE` |
| 漢字の辞書 `k1_dict_4mb.bin` | NAIST-JDIC の派生（修正 BSD、`firmware/data/sanotts/COPYING.naist-jdic`） |
| sanoTTS-jp のソースの写し | `firmware/third_party/sanoTTS-jp` の `LICENSE` / `NOTICE.md` |
| 姿勢推定 x-io Fusion の写し | MIT（`firmware/third_party/Fusion/LICENSE.md`） |
| Open JTalk 由来のコード | 各 `COPYING` / `LICENSE.open_jtalk` |

v5 の pf の声 female2pf-v5-r256 / man6qx-v5-r256 は、nonkiTTS の元の声の run（female2pf は、公開版 https://github.com/kabayan/nonkiTTS の `release.json` v5-20261130-01 と同じ run）を、復号器の頭の幅だけ 256 にして学び直したものです（教師の音声と文は元と同じ。詳しくは `artifacts/tts-r256/NOTICE.md`）。

1. 学習素材の音声は、Irodori-TTS v4.1 Small（Aratako/Irodori-TTS-v4.1-Small、MIT）で作りました。実在の人の録音は使っていません（man6qx の話者データも Irodori-TTS で作ったものです。作者の申告。man6qx の生成に使ったサーバーの記録上のモデル名は Irodori-TTS-v4.1-Small-MF で、上の Aratako/Irodori-TTS-v4.1-Small と同じ重みかは確かめていません。`artifacts/tts-r256/NOTICE.md` §5）。文は ROHAN4600（CC0-1.0）・ITA コーパス（パブリックドメイン / Unlicense）・AICA コーパス（CC0-1.0）・COEIROINK コーパス（パブリックドメイン / Unlicense）です（man6qx の文は、学習の道具が読み込めるこの 4 つのコーパスの文の組から選びました）。
2. その音声だけから、sanoTTS-jp を参考に作り直した nonkiTTS v5 の構成で声のモデルを学習しました。female2pf には、つくよみちゃんコーパス由来の教師・ラベル・重みを使っていません。
3. Irodori-TTS の model card の Ethical Restrictions に合わせ、この声の利用者にも、他人の声へのなりすまし（本人の明示的な同意がない場合）と、人を誤解させる・誤情報を広める目的での利用をしないよう求めます（全文は `artifacts/tts-r256/NOTICE.md`）。

英語の声 female2-en-r256 は、日本語の声 female2 と同じ声の英語の音声を教師にして学習しました。英文は Common Voice（CC0）の文です。教師の音声は、female2 の日本語の参照音声から Chatterbox（MIT）で英語の参照を作って resemble-enhance（MIT）で整え、その参照から Qwen3-TTS（Apache-2.0）で読ませたものです。実在の人の録音は使っていません。詳しくは `artifacts/tts-en/NOTICE.md` を見てください。

英語の声 man2-en-r256 の学習の英文は Common Voice（CC0）です。日本語の man2 の参照から、多言語版 Chatterbox（MIT）で英語の参照を作って resemble-enhance（MIT）で整え、Qwen3-TTS（Apache-2.0）で学習の英文を読ませました。日本語の man2 は CC0・パブリックドメイン・Unlicense の文を Irodori-TTS で読ませた音声だけから学習しました。出所は `artifacts/tts-en/NOTICE.md` に記載しています。
