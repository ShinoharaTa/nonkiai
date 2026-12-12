# 導入と設定

[README へ戻る](../README.md) | [English](setup.en.md)

## 必要な環境

M5Stack ATOMS3R と Atomic Voice Base、または M5Stack の StackChan、USB-C ケーブル、PC の Chrome / Edge が必要です。手元でビルドするときは ESP-IDF 5.4.4、手元で画面を配るときは Python 3 を使います。

<a id="s5"></a>

## 公開ページで使う

PC の Chrome / Edge があれば、clone も Python も要らずに、公開ページ（GitHub Pages）から ATOMS3R の設定と書き込みができます。

| 画面 | URL | つなぎ方 |
|---|---|---|
| 設定の画面 | https://kabayan.github.io/nonkiai/ | Bluetooth（Web Bluetooth） |
| 書き込みの画面 | https://kabayan.github.io/nonkiai/model-flasher.html | USB（Web Serial）または Bluetooth（ページの上の切り替え） |

- 書き込みの画面で書けるのは、このリポジトリに同梱のものです（幅 256 の pf の声 female2pf・man6qx、英語の声 female2 (EN)・man2 (EN) と組の英語の辞書、共通辞書、ユーザー辞書、ビルド済みのアプリ、起動語の重み（「のんきちゃん」の 1 つ）、全体の一式。StackChan をつなぐと StackChan 向けのアプリと全体の一式）。手元の中継サーバ（下の「ブラウザから書き込む」）が返すものと同じバイト列を、静的なファイルにして置いてあります。ボタンや文にある「中継サーバ」は、公開ページでは、ページと一緒に配られている同梱のファイルのことです。
- 公開ページの中身は、同期したときのコミットのものです（アプリは `firmware/prebuilt/` のビルド済みのもので、`build-info.json` に元のコミットが書いてあります）。`docs/` は同期のたびに作り直されるので、直接は直しません。
- 書き込みの手順（USB・Bluetooth・全体を書く）と、書くと元に戻せないことは、下の「実機への書き込み」「ブラウザから書き込む」と同じです。

<a id="s6"></a>

## ビルド

必要なもの:

- M5Stack ATOMS3R と Atomic Voice Base（または M5Stack の StackChan）、USB-C ケーブル
- ESP-IDF 5.4.4（版は `firmware/dependencies.lock` に固定されています）

ESP-IDF の `export.sh` を読み込んだシェルで実行します。

```sh
cd firmware
idf.py set-target esp32s3
idf.py build
```

StackChan 向けは、別のビルドディレクトリと設定でビルドします（区画表は 16 MB の `partitions_stackchan.csv`）。

```sh
cd firmware
idf.py -B build_stackchan -D SDKCONFIG=sdkconfig.stackchan -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.stackchan" build
```

StopWatch 向けも、別のビルドディレクトリと設定でビルドします（区画表は ATOMS3R と同じ `partitions.csv`）。初めて書くときは、ビルドに続けて `flash` で全体（アプリ・声のモデル・辞書・音声認識の重み）を書きます。

```sh
cd firmware
idf.py -B build_stopwatch -D SDKCONFIG=sdkconfig.stopwatch -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.stopwatch" build
idf.py -B build_stopwatch -D SDKCONFIG=sdkconfig.stopwatch -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.stopwatch" -p <PORT> flash
```

出荷時のファームなど、別のファームが入っていた StopWatch に初めて書くときは、先に設定の領域とユーザー辞書の領域を空にします（前のファームのデータが残っているためです）。書き込みに失敗するときは、USB をつないだまま電源ボタンを長押しして（緑の LED が点滅）、ダウンロードモードにしてからやり直します。

```sh
python -m esptool --chip esp32s3 -p <PORT> erase_region 0x9000 0x6000
python -m esptool --chip esp32s3 -p <PORT> erase_region 0x795000 0x6B000
```

ソースと重みはリポジトリに入っています。ビルドのときにネットから取ってくるのは、ESP-IDF の依存コンポーネントだけです。

<a id="s7"></a>

## 実機への書き込み

<a id="s8"></a>

### ビルドせずに書く（いちばん手軽）

ESP-IDF が無くても、ビルド済みの一式（`firmware/prebuilt/`）をそのまま書けます。中身は `idf.py flash` が書くものと同じです（ブートローダー 0x0・パーティション表 0x8000・アプリ 0x10000・声のモデル female2pf の 0x1D7000（v5 の pf の声。幅 256。声の値の記録は無い）・辞書 0x321000・音声認識の重み 0x601000）。ユーザー辞書（0x795000）は含まれません（`idf.py flash` も書きません。使うときは下の「ユーザー辞書」）。どのソースのコミットからビルドしたかは `firmware/prebuilt/build-info.json` に書いてあります。StackChan 向けのビルド済みの一式は `firmware/prebuilt-stackchan/` です（同じ中身に、字幕のフォントを 0x800000 に足したもの。esptool で書くときはこのディレクトリで同じコマンドを実行します）。

どちらの方法でも ATOMS3R の今の中身は上書きされ、元には戻せません。

**公開ページで書く**（Chrome / Edge だけ。clone も Python も要りません）

1. https://kabayan.github.io/nonkiai/model-flasher.html を開きます。
2. 「端末に USB で接続」で ATOMS3R のポートを選びます。
3. 「全体を書く（idf.py flash と同じ）」で「中継サーバの一式を取得」（公開ページに置いてある、ビルド済みの一式です）を押し、「全体を書く」を押します。

**ブラウザで書く**（Python 3 と Chrome / Edge だけ。手元で画面を配ります）

1. リポジトリのルートで `python3 tools/model_flasher_server.py` を実行し、http://localhost:8095/ を開きます。
2. 「端末に USB で接続」で ATOMS3R のポートを選びます。
3. 「全体を書く（idf.py flash と同じ）」で「中継サーバの一式を取得」を押し、「全体を書く」を押します。

くわしくは下の「ブラウザから書き込む」を見てください。

**esptool で書く**（コマンド 1 行）

```sh
pip install esptool
cd firmware/prebuilt
esptool.py --chip esp32s3 -p <PORT> write_flash @flash_args
```

`<PORT>` は ATOMS3R のシリアルポートです（Linux なら `/dev/ttyACM0`、Windows なら `COM3` など）。esptool v5 では `esptool --chip esp32s3 -p <PORT> write-flash @flash_args` とも書けます。書き終わると ATOMS3R が再起動します。

<a id="s9"></a>

### ファイルの場所

書き込むファイルは、リポジトリの中の次の場所にあります。

| ファイル | 中身 | 使う場面 |
|---|---|---|
| `artifacts/tts-r256/female2pf-v5-r256-int8.bin` | 声のモデル female2pf（v5 の pf の女声。幅 256。既定。声の値の記録は無い） | `idf.py flash`・ビルドせずに書く・ブラウザ（声の一覧に出る） |
| `artifacts/tts-r256/man6qx-v5-r256-int8.bin` | 声のモデル man6qx（v5 の pf の男声。幅 256） | `idf.py flash`（`-DNK_MODEL_BIN` で指定）・ブラウザ（声の一覧に出る） |
| `firmware/data/sanotts/v5/userdict_v5_20261129d_region.bin` | ユーザー辞書（v5-20261129d。pf の声と組。英単語入り）の領域イメージ（438,272 B） | 別に書く（0x795000。`idf.py flash` もビルド済みの一式も書かない）・ブラウザ（USB。「手元のユーザー辞書の領域イメージ」） |
| `firmware/data/sanotts/v5/userdict_region.bin` | 旧い 5 語のユーザー辞書の領域イメージ（64 KB。英単語は読めない） | ブラウザ（USB。「手元のユーザー辞書の領域イメージ」で選ぶ予備。中継サーバは区画表の移行の一式にだけ配る）。今の区画表にも前の区画表にも入る |
| `firmware/data/sanotts/k1_dict_4mb.bin` | 漢字の辞書 | `idf.py flash`・ブラウザ |
| `firmware/data/stt32/sing/weights_partition.bin` | 音声認識の重み（21 出力。「歌って」「ありがとう」「おはなし」が出る。形式は WKH3） | `idf.py flash`・ブラウザ（起動語の一覧の「のんきちゃん」）。ビルド済みの一式（`firmware/prebuilt/`）が書く重みも、その `flash_args` が指すこのファイル |
| `firmware/build/nonkiact2_sampler.bin` | アプリ（ビルドすると作られる） | `idf.py flash`・ブラウザ |
| `firmware/prebuilt/` | ビルド済みのブートローダー・パーティション表・アプリと、書き込み先の一覧（`flash_args`・`flasher_args.json`） | ビルドせずに書く |
| `firmware/prebuilt-stackchan/` | StackChan 向けのビルド済みの一式（`flash_args` が字幕のフォント `firmware/data/fonts/japan_gothic_p_32.u8g2` も 0x800000 に書く） | StackChan にビルドせずに書く・ブラウザ（StackChan をつないだとき） |

<a id="s10"></a>

### USB で書き込む（初回）

```sh
idf.py -p <PORT> flash
```

`<PORT>` は ATOMS3R のシリアルポートです（Linux なら `/dev/ttyACM0` など）。初回はアプリ・声のモデル（既定は v5 の pf の女声 female2pf。v5 には声の値の記録はありません）・辞書・音声認識の重みをまとめて書き込みます。2 回目以降でアプリだけを変えたときは、`idf.py -p <PORT> app-flash` で足ります。ただし、区画表や声、音声認識の重みの形式が変わる更新（例: pf の声への移行、起動語の重みの形式 WKH3 への移行〔区画表の位置も動く〕）では `app-flash` では足りず、全体の書き込み（`idf.py -p <PORT> flash`）が要ります。音声認識の重みはアプリの量子化の表と組でないと、起動時に断られて聞き取りが始まりません（今のアプリは、現行の `stt32w` 区画に収まる 17〜21 出力の WKH3 重みを 1 本のアプリのまま差し替えて読めます。固定出力だった前のアプリや WKH2 までしか読めないアプリからの移行ではアプリと重みの更新が要り、ブラウザの USB の画面はアプリだけを書くときも端末に残る重みとの組を照らして、組でなければ書かずに止めます）。区画表が古い端末にアプリだけを書くと、声とアプリのフラグが食い違い、起動のログに赤い行（「声とアプリのフラグが食い違っている」）が出て、声が黙って変わります（ブラウザの画面はこの書き方を止めます）。区画表が今の世代でない端末（旧い世代・前の世代・DLS-234 の世代・DLS-247 の世代）は、全体を書き直して今の表にします（`idf.py flash`、またはブラウザの USB の画面の「全体を書く」）。書き込み済みのユーザー辞書は、旧い世代・前の世代・DLS-234 の世代では置き場所が変わるので残らず、書いた後に別に書きます。DLS-247 の世代から今の世代へは、ユーザー辞書の区画（0x795000 から 0x6B000 = 438,272 B）が同じ位置・同じ大きさのままなので、書き込み済みのユーザー辞書は残り、書き直さなくてかまいません（ブラウザの画面で、別のファームが入っていた端末へ書くときは、一式に含まれない領域を空にするので別です。下の「全体を書く」を見てください）。

2026-12-10 の版（DLS-312）で、アプリの区画（factory）を広げ、声の区画（model）を 0x1D7000 に動かしました（辞書・音声認識の重み・ユーザー辞書の区画は同じ番地のままです）。それより前の版を書いた端末は、`idf.py -p <PORT> flash` で全体を書き直してください。ブラウザの USB の画面なら、2026-12-04〜12-09 の版（DLS-268 の世代）の端末は「区画表の移行」で、辞書・起動語・ユーザー辞書を残したまま移れます。それより前の世代は「全体を書く」を使います。

旧い build ディレクトリから幅 256 の pf の v5 に移るときは、声のモデルとフラグを `-D` で全部明示すると確実です（モデルのパスと、復号器の幅 `NONKI_DEC_HEAD`、3 つのフラグ。ファームの既定の `NONKI_DEC_HEAD` は 256 で、同梱の声も幅 256 です。幅が合わないと configure が止まります）。既存の build ディレクトリは、前の configure のモデル（`NK_MODEL_BIN`）がキャッシュに残り、既定より優先されます。幅 512 の旧い声や pf 前の声は、このリポジトリには入っていないので、キャッシュにそれらが残った build ディレクトリで `-D` 無しだと「model image is missing: …」で configure が止まります（その場合は、`-D` で声を指定するか、build ディレクトリを作り直します）。

```sh
idf.py -DNK_MODEL_BIN="$PWD/../artifacts/tts-r256/female2pf-v5-r256-int8.bin" -DNONKI_DEC_HEAD=256 \
    -DNONKI_PHRASE_RULE_SBV2=0 -DNONKI_TAIL_PAUSE=0 -DNONKI_S_V=1.04f build
idf.py -p <PORT> flash
```

`-D` 無しで build したときも、キャッシュに旧い既定（消した v2-excite の声のパスと PHRASE=1 / TAIL=1 / S_V=1.0f）がそのまま残っているだけなら、ビルドが新しい既定（v5）に移して警告を出します（v2-excite の声は同梱をやめたので、使い続ける設定はありません）。

声を男声（man6qx）にするときは、ビルドのときに重みを指定します（v5 の pf の男声。幅 256）。

```sh
idf.py -DNK_MODEL_BIN="$PWD/../artifacts/tts-r256/man6qx-v5-r256-int8.bin" \
    -DNONKI_PHRASE_RULE_SBV2=0 -DNONKI_TAIL_PAUSE=0 -DNONKI_S_V=1.04f build
idf.py -p <PORT> flash
```

ひとつ前の v2-excite の声（female2 / man2）は、使わなくなったので同梱をやめました（重み・bundle・声の値の記録を消しました）。今の写し（`firmware/third_party/sanoTTS-jp`、nonkiTTS-dev f624d1a）は、v2-excite の声が使う SBV2 の句境界の規則（PHRASE_RULE_SBV2）を実装していないので、`-DNONKI_PHRASE_RULE_SBV2=1` は configure が止めます（DLS-231）。ビルドは声とフラグの組を照らし、食い違えば止まって直し方を出します。

<a id="s11"></a>

#### ユーザー辞書（任意）

ユーザー辞書（v5-20261129d。pf の声と組。共通の語表と英単語。AI・どこから・寒がり・在り・在る も入っています）は、`idf.py flash` もビルド済みの一式も書きません。使うときは別に書きます（区画表は 0x795000 から 438,272 B）。SUD1 のヘッダ込みで 437,441 B なので、DLS-234 の世代の 128 KB（0x7E0000）にも、前の区画表の 64 KB（0x620000）にも入りません。書き込みは、どこで実行するかでファイルのパスが変わります。

ビルドして `idf.py flash` で書いた場合は、`firmware` ディレクトリで実行します（ESP-IDF の `export.sh` を読み込んだシェル）。

```sh
cd firmware
python -m esptool --chip esp32s3 -p <PORT> write_flash 0x795000 data/sanotts/v5/userdict_v5_20261129d_region.bin
```

ビルド済みの一式（`firmware/prebuilt/`）で書いた場合は、`firmware/prebuilt` ディレクトリで実行します（`pip install esptool` した環境）。

```sh
cd firmware/prebuilt
esptool.py --chip esp32s3 -p <PORT> write_flash 0x795000 ../data/sanotts/v5/userdict_v5_20261129d_region.bin
```

<a id="s12"></a>

### ブラウザから書き込む

PC の Chrome / Edge から USB（Web Serial）または Bluetooth（Web Bluetooth）で ATOMS3R に書き込めます。ページの上の切り替えで経路を選びます。ほかのサーバーやネットのサービスは要りません（USB の画面が読み込む esptool-js だけはネットから取ります）。USB はアプリ・声のモデル・辞書・ユーザー辞書・起動語を書けて、初めての ATOMS3R（出荷時のファームなど、別のファームが入っているもの）や旧い区画表の ATOMS3R には「全体を書く」を使います。Bluetooth は声のモデルと辞書だけを書けます（アプリ・区画表・ユーザー辞書・起動語は書けません）。以下は USB の説明で、Bluetooth は最後の「Bluetooth で書く」です。

USB の画面の先頭は、「1. 端末に USB で接続 → 2. 言語を選ぶ → 3. 声を選ぶ → 4. 起動語を選ぶ → 5. 書く」の案内です。つなぐと機種（ATOMS3R 系 / StackChan）と端末の今の声の言語が出て、言語・声・起動語を選んで「書く」を押すと、端末の今の中身と違うものだけを確かめてから書きます（アプリ・辞書・声・ユーザー辞書・起動語・全体の書き込みのどれが要るかは画面が決めます）。下の手順の個別の欄は、「詳しい設定」として畳んであります。

1. リポジトリのルートで次を実行し、http://localhost:8095/ を開きます。Web Serial は HTTPS か localhost でしか動かないので、手元で画面を配ります（clone が要らないときは、上の「公開ページで使う」）。

   ```sh
   python3 tools/model_flasher_server.py
   ```

2. 「端末に USB で接続」で ATOMS3R のポートを選びます。別のファームが入っていると「端末に nonkiact2 のパーティション表がありません」と出ますが、接続はそのまま残ります。下の「全体を書く」に進んでください。
3. 書くものを選びます。
   - 声のモデル（v5）: 「声の一覧を取得」を押すと、手元の v5 の pf の声（`artifacts/tts-r256/` の幅 256 の female2pf と man6qx。表示は `female2pf-v5-r256` / `man6qx-v5-r256`）が一覧の先頭に出ます。選んで「選んだ重みを取得」を押します。画面は、重みの語彙の行数（v5 は 58 行）とフラグの組が合っていること、端末のアプリのフラグ（`256,1,0,0,1`）と一致することを確かめてから書きます。声の値の記録（v5 は k=1 整形なし・vnoise 0.03 で、記録なしと同じ音）もいっしょに書き、端末の名前は `female2pf-v5-r256` / `man6qx-v5-r256` になります。
   - 声のモデルの bundle の ZIP: 「手元のモデル bundle（.zip）を選択」で選びます。素の `.bin` は選べません。v5 の bundle の ZIP が要るとき（「手元のモデル bundle」で選ぶ・別の PC へ渡す）は、`python3 tools/local_bundles.py <出力先>` で重みから作れます（ZIP は置いていません。同じ重みから毎回同じバイト列ができます）。ひとつ前の v2-excite の bundle は同梱をやめました。
   - 共通辞書（本辞書）: `firmware/data/sanotts/k1_dict_4mb.bin`
   - ユーザー辞書（声ごと）: 手元の v5 の声を選ぶと、その声と組のユーザー辞書（v5-20261129d。英単語入り。今の区画表のとき）が「ユーザー辞書（声ごと）」の欄にいっしょに入ります。端末の共通辞書（本辞書）が、組の共通辞書と同じと「照合」で確かめられたときだけ書けます。声と組でない手元のものは、「手元のユーザー辞書の領域イメージ」で `firmware/data/sanotts/v5/userdict_v5_20261129d_region.bin` を選びます（予備）。端末の中身と同じなら書きません。
   - アプリ: `firmware/build/nonkiact2_sampler.bin`（ビルドした場合）
4. 「照合」で違うものを確かめ、「書き込む」を押します。

書き込みが途中で切れたときは、もう一度つないで「照合」からやり直してください。アプリが起動しなくなったときは、下の「全体を書く」か `idf.py -p <PORT> flash` で書き直せます。

<a id="s13"></a>

#### Bluetooth で書く

ページの上の切り替えで「Bluetooth（Web Bluetooth）」を選び（`http://localhost:8095/#ble` でも開けます）、「端末を探して接続」→ 声の一覧（USB と同じ。手元の v5 の声が先頭）か辞書を選び、「端末の中身と照合」→「このモデルを書き込む」を押します。USB のケーブルは要りませんが、次のことに気をつけてください。

- 書けるのは声のモデル（と声の値の記録）と辞書のどちらか 1 つです。アプリ・区画表・ユーザー辞書は書けません（端末の書き込み口が、声のモデルと辞書の 2 つの領域だけだからです）。v5 の声に付けるユーザー辞書は USB の画面で書いてください。
- 旧い区画表の端末には v5 の声が入りません。Bluetooth では区画表を書けないので、画面は書かずに理由を出します。USB の「全体を書く」で今の表にしてください。
- Bluetooth で書いたあとに声が出なかった事例が 1 件あり、原因はまだ分かっていません。書いたあとは USB を一度抜いて差し直し、端末の電源を入れ直してください。

<a id="s14"></a>

#### 全体を書く（`idf.py flash` と同じ一式）

画面は `firmware/build/flasher_args.json` が並べるファイルを、`idf.py flash` と同じアドレスに書きます。ビルドしていなければ（`firmware/build/` が無ければ）、ビルド済みの `firmware/prebuilt/flasher_args.json` を使います。

1. 接続したあと、「全体を書く（idf.py flash と同じ）」の「中継サーバの一式を取得」を押します。ブートローダー・パーティション表・アプリ・声のモデル（v5 は声の値の記録なし）・辞書・音声認識の重みが一覧に出ます。
2. 「全体を書く」を押し、確認で OK を押します。全部で約 8 MB あるので数分かかります。書いたあとは、領域ごとに端末の中身を照合してから端末をリセットします。

今の中身は保存しないので、元のファームには戻せません。別のファームが入っていた ATOMS3R では、一式に含まれない設定の領域（nvs・phy_init・userdict）も空にします。nonkiai（旧 nonkiact2）を書いたことのある ATOMS3R では、設定（nvs）は残ります。ユーザー辞書（userdict）は、今の世代と DLS-247 の世代の ATOMS3R では残り（位置・大きさが同じです）、旧い世代・前の世代・DLS-234 の世代の ATOMS3R では残りません（置き場所が変わるので、書いた後に別に書きます）。

<a id="s15"></a>

## 設定の画面を開く

公開ページなら、https://kabayan.github.io/nonkiai/ を Chrome / Edge で開き、「つなぐ」で ATOMS3R（端末名 `nonkiai`。以前の版は `nonkiact2`、以前つないだことのある PC やスマホでは OS が覚えた古い名前が出ることがあります）を選びます（Bluetooth）。手元で配るときは、次のとおりです。

1. リポジトリのルートで `python3 tools/model_flasher_server.py` を実行します。
2. http://localhost:8095/index.html を Chrome / Edge で開き、「つなぐ」で ATOMS3R（`nonkiai`）を選びます（Bluetooth）。
