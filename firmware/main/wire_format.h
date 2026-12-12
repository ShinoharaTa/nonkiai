// 収録用 IMU ストリーミングの wire 仕様（草案 DLS-003 / DLS-018）。
//
// 設計上の不変条件:
//   - デバイスは生の ADC 値のみを送る。基準点補正・キャリブレーションを一切かけない。
//     基準点の取り方そのものが後段 (P3) の検討対象なので、原本を加工しない。
//   - サンプルは accel の新着を基準に 1 本立てる。gyro / mag は直近のラッチ値を同梱する。
//   - seq は起動から単調増加。ブラウザ側はこの連番のギャップで取りこぼしを検出する。
#pragma once

#include <stdint.h>

#define NK_WIRE_VERSION 1

// C でも、厳密な C++（-std=c++17。ホストの試験が使う）でも使える静的な検査（歌の置き場 song_store.h が、この定数を使うために include する）。
#ifdef __cplusplus
#define NK_WIRE_STATIC_ASSERT(cond, message) static_assert(cond, message)
#else
#define NK_WIRE_STATIC_ASSERT(cond, message) _Static_assert(cond, message)
#endif

// パケット = ヘッダ 11B + サンプル 18B × n。
// notif 実績の MTU 247 (payload 244B) で n = (244 - 11) / 18 = 12。
#define NK_SAMPLE_BYTES 18
#define NK_PKT_HEADER_BYTES 11
#define NK_MAX_SAMPLES_PER_PKT 12

// CTRL characteristic (write) のオペコード
enum {
    NK_CTRL_START          = 0x01,  // [0x01]
    NK_CTRL_STOP           = 0x02,  // [0x02]
    NK_CTRL_SET_ODR        = 0x03,  // [0x03][odr_hz:u16 LE]
    NK_CTRL_MARKER         = 0x04,  // [0x04][marker_id:u32 LE]
    // 誘導音。第 2 音は省略可 (5 バイトなら単音、9 バイトなら 2 音を連続再生)。
    NK_CTRL_BEEP           = 0x05,  // [0x05][freq1:u16 LE][ms1:u16 LE]([freq2:u16 LE][ms2:u16 LE])
    // P5-4: 音声設定制御
    NK_CTRL_VOICE_CFG_SET  = 0x10,  // [0x10][action_name_null_term][utf8_text_null_term]
    NK_CTRL_VOICE_CFG_SAVE = 0x11,  // [0x11] (NVSへ保存)
    NK_CTRL_VOICE_CFG_LOAD = 0x12,  // [0x12] (NVSから再読み込みして全通知)
    NK_CTRL_VOICE_SAY      = 0x13,  // [0x13][utf8_text_null_term] (WebUIからのテスト発声)
    NK_CTRL_VOICE_SET_VOL  = 0x14,  // [0x14][volume:u8 (0-255)] (DLS-021: 音量設定)
    // DLS-026: 音声・量子化テスト制御
    NK_CTRL_VOICE_TEST_QUANT = 0x15, // [0x15][quant_mode:u8 (0=16bit, 1=8bit, 2=4bit-adpcm)]
    NK_CTRL_VOICE_SAY_WAV    = 0x16, // [0x16][utf8_text_null_term] (WAV連結限定テスト)
    // 専用設定画面の名前。SAVE は [0x18] または [0x18][name\0]。
    NK_CTRL_NAME_SET         = 0x17, // [0x17][utf8_name_null_term] (RAMのみ)
    NK_CTRL_NAME_SAVE        = 0x18, // [0x18]([utf8_name_null_term]) (NVSへ保存)
    NK_CTRL_NAME_LOAD        = 0x19, // [0x19] (NVSから読み込み)
    NK_CTRL_SWAP_NOD_TILT    = 0x1A, // [0x1A][enabled:u8] (即時反映してNVS保存)
    NK_CTRL_TIME_SYNC        = 0x1B, // [0x1B][unix_ms:i64 LE][utc_offset_minutes:i16 LE]
    // DLS-222: [0x1C] + 2 日（今日・明日）× [year:u16 LE][month:u8][day:u8][code:u8][tmax:i8][tmin:i8] + [place_len:u8][place: place_len B]
    //   place は端末が話す場所の読み（UTF-8 のかな）。長さは 16 + place_len B（place_len は 1..48、最大 64 B。CTRL の受け口は 128 B まで。
//   MTU 67 以上で 1 回の書き込みに収まる。名前や発話の書き込みも同じ前提）。
    //   旧 11 B の形（気温・場所なし）は拒否する（画面と同梱）。place_len の不一致・空・48 超・NUL・不正な UTF-8・制御文字も拒否し、
    //   2 日分と場所は一括で置き換わる（全部か無しか、DLS-127）。
    NK_CTRL_WEATHER_SET      = 0x1C,
    NK_CTRL_WEATHER_GET      = 0x1D, // [0x1D] (today's and tomorrow's valid stored forecasts)
    // 0x1E / 0x1F は声モデルの取得・切替だった（DLS-150 で廃止。声は model パーティションの 1 本だけ）。再利用しない
    // Only supported by builds with NONKI_LISTEN_DIAGNOSTICS=ON.
    NK_CTRL_LISTEN_DIAGNOSTIC = 0x20, // [0x20][dump_pcm:u8 0/1] (sampler-owned listen request)
    NK_CTRL_IR_TEST          = 0x21, // [0x21][direction:u8][request:u32 LE], exactly 6B
    // 0x22 は聞き取った方向の IR 自動送信の ON/OFF だった（認識モードに置き換え、stt32 DLS-1082）。再利用しない
    NK_CTRL_IR_HOLD          = 0x23, // [0x23][direction:u8][mode:u8 0=NEC repeat/1=full frames][count:u8 1..30][interval_ms:u16 LE 108..500][request:u32 LE], exactly 10B
    NK_CTRL_VOICE_F0K        = 0x24, // [0x24][k:f32 LE] = 5B: 声の高さの倍率 k（0.5〜3.0）を変えて NVS に保存 / [0x24] = 1B: 書き込んだ記録の値に戻す。記録が無い・中心が無いモデルは拒否（DLS-157）
    NK_CTRL_LISTEN_MODE      = 0x25, // [0x25][mode:u8 0=ぬいぐるみ/1=おもちゃ], exactly 2B (即時反映してNVS保存。stt32 DLS-1082)
    NK_CTRL_IR_PIN           = 0x26, // [0x26][pin:u8 0=GPIO47/1=GPIO2], exactly 2B; apply and save NVS
    // DLS-221: 声のリミッタ・5 kHz の EQ。次の発話の頭から効く（RAM のみ。保存は音量と同じ CFG_SAVE [0x11]）。
    NK_CTRL_VOICE_DSP        = 0x27, // [0x27][limiter:u8 0/1][eq:u8 0/1][eq_cut_db:u8 0..10], exactly 4B。範囲外は拒否
    // DLS-223: 声の話す速さ。次の発話の頭から効く（RAM のみ。保存は音量・DSP と同じ CFG_SAVE [0x11]）。起動時にためた相づちは再起動後に新しい速さになる。
    NK_CTRL_VOICE_RATE       = 0x28, // [0x28][rate_x100:u8 70..150、5 の倍数（0.7〜1.5 倍、100 = 1.0 倍）], exactly 2B。範囲外・刻み外は拒否
    // DLS-250: サーボ（Grove 黄線 GPIO2 の SG90）の有効・無効。即時に効き（有効 = 初期位置 65° の PWM を出す。無効 = PWM を止めて GPIO2 を放す）、NVS `servo_en` に保存して
    // 再起動後も使う（既定は無効）。外付け IR（ir_pin=1。同じ GPIO2）とは排他: ir_pin=1 のとき、または外付け IR の送信が進行中・順番待ちのとき
    // （送信先を内蔵へ替えた後でも、受け付けた外付けの送信は GPIO2 へ送り続ける）1 にする要求は拒否して何も変えない。長さ違い・0/1 以外も拒否。
    // 拒否したときも STATUS [0xA0] で今の値を返す（排他違反のとき。画面が試した値のまま残らないように）。
    NK_CTRL_SERVO            = 0x29, // [0x29][enabled:u8 0/1], exactly 2B
    // DLS-253: サーボを試しに動かす（設定の画面 webui/settings.html の「サーボ」）。サーボを 20〜65° の好きな角度へ寄せる。角度は本体に保存しない（NVS は触らない）。
    // 寄せは瞬きの寄せと同じ 2°/25 ms（最大 45° で約 0.6 秒）で、着いたらその場で止まり、そこから話す往復・瞬きの動きは今どおり続く（話している最中に送ったら、
    // 往復は止まらず送った角度から続く）。可動域（20〜65°）の外・長さ違い・サーボが付いていない（無効・付け損ね・外付け IR が GPIO2 を持っている）ときは
    // BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN で拒否して何もしない（GPIO2 に何も出さない）。STATUS は出さない（有効・無効は STATUS [0xA0] で知る）。
    NK_CTRL_SERVO_ANGLE      = 0x2A, // [0x2A][deg:u8 20..65], exactly 2B
    // DLS-254: 何もしていないときの瞬きに合わせたサーボの動き（今の角度から 8°。DLS-251 / DLS-252）の有効・無効。設定の画面（webui/settings.html）で、角度を合わせる
    // （キャリブレーション）間だけ止めるために置く。即時に効き（無効の間は瞬きがあっても動かず、有効に戻しても止めていた間の瞬きでは動かない。瞬きの寄せの途中で無効にしたら、
    // その寄せは最後まで行って止まる）、NVS `servo_blink` に保存して再起動後も使う（既定は有効 = 今までの動き）。往復・65° への寄せ・角度の試し（0x2A）は変えない。
    // サーボの有効・無効（0x29）や外付け IR（ir_pin=1）とは独立（排他は無関係。サーボが無効でも変えられ、GPIO2 には何も出さない）。長さ違い・0/1 以外は拒否して何も変えない。
    NK_CTRL_SERVO_BLINK      = 0x2B, // [0x2B][enabled:u8 0/1], exactly 2B
    // DLS-258: 歌（設定の画面 webui/settings.html の「歌」）。曲は本体の「ためる場所」（NK_SONG_MAX_BYTES = 1,536 B まで。起動語の「歌って」が使う歌の領域とは別）に 1 行ずつ足し、
    // 試しに歌う・本体に保存する。形が合う命令（長さ・番号が範囲内）は、成功も失敗も STATUS [0xA2] で結果を返す（op・成功・理由・読めなかった行・ためた大きさ）。
    // 形が合わない命令（長さ違い・範囲外の番号）は BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN で拒否して何も変えない（結果も出さない）。
    // 画面は、書き込みが済んだ（応答つきの書き込み）後、同じ op の結果を待つ。
    // 歌っている間は CLEAR / ADD / SAVE / DELETE / RESTORE / PLAY を断る（reason = BUSY）。SAVE / DELETE / RESTORE は NVS（フラッシュ）を書くので、発話中・モデル書き込み中も断る（NK_CTRL_VOICE_F0K と同じ）。
    // 曲の番号 id（一覧 [0xA3]・DELETE・RESTORE・PLAY が同じ番号で曲を指す）: 0〜2 = 本体に入っている 3 曲（アプリの中の読み取り専用のデータ）、3〜5 = 足した曲の番号 1〜3（NVS）。足した曲を消しても番号は詰めない。
    NK_CTRL_SONG_CLEAR       = 0x2C, // [0x2C], exactly 1B。ためた曲を空にする
    NK_CTRL_SONG_ADD         = 0x2D, // [0x2D][line:UTF-8 1..150B], 2..151B。ためた曲に 1 行足す（改行・NUL は入れない。足すたびに行は 1 つ増え、行ごとに 1 B の改行を数える）
    NK_CTRL_SONG_TRY         = 0x2E, // [0x2E], exactly 1B。ためた曲を端末の解析器で確かめ、読めれば今の声で歌い出す（保存しない。歌の停止は画面ボタンか [0x2F]）
    NK_CTRL_SONG_STOP        = 0x2F, // [0x2F], exactly 1B。歌っていれば止める（reason = NOT_SINGING: 歌っていなかった）
    NK_CTRL_SONG_SAVE        = 0x30, // [0x30], exactly 1B。ためた曲を確かめ、読めれば NVS（名前空間 nk_songs）の空いている番号（id 3〜5）へ保存する。保存したらためた曲は空になる
    NK_CTRL_SONG_LIST        = 0x31, // [0x31], exactly 1B。曲の一覧（本体の 3 曲と足した曲）を STATUS [0xA3] で 1 件ずつ通知する（結果 [0xA2] は出さない）
    // 消す。id 0〜2（本体の曲）は、曲そのものは消さず「歌わない」印を NVS（名前空間 nk_songs、キー preset_off）に保存する（印を付けた曲は「歌って」の候補から外れ、選んで歌わせることもできない。
    // 前に歌った曲だったら忘れる）。id 3〜5（足した曲）は NVS から消す。歌える曲（印の無い本体の曲 ＋ 歌える足した曲）が 1 曲だけのとき、その曲は消せない（reason = LAST_SONG）。
    // 消す対象が無いとき（足した曲の番号が空・本体の曲に印が付いている）は reason = NO_SUCH。範囲外の id（6 以上）は拒否
    NK_CTRL_SONG_DELETE      = 0x32, // [0x32][id:u8 0..5], exactly 2B
    // 一覧の曲を選んで歌わせる（ためた曲は変えない。歌い出した後の止め方・歌っている間の扱いは TRY と同じ）。本体の曲に印が付いている・足した曲が空のときは reason = NO_SUCH、
    // 足した曲が読めないとき（起動時に解析器で読めなかった曲）は reason = BAD_SONG。歌い出したら、その曲を「前に歌った曲」として覚える（次の「歌って」は同じ曲を選ばない）
    NK_CTRL_SONG_PLAY        = 0x33, // [0x33][id:u8 0..5], exactly 2B
    // 印を外す（本体の曲だけ。「歌って」の候補に戻る）。印の無い曲・足した曲の id は reason = NO_SUCH
    NK_CTRL_SONG_RESTORE     = 0x34, // [0x34][id:u8 0..5], exactly 2B
    // 字幕の入切（nonkiai-stackchan-dev DLS-095 の移し。DLS-284）。画面の下に話している文・歌っている歌詞を出す。発話と歌を別々に持つ。[0x35][speech:u8 0/1][song:u8 0/1], exactly 3B
    // 受けるのは StackChan のビルド（Kconfig の NK_BOARD_STACKCHAN。DLS-281。字幕のフォントを持つ font 区画から字を読めたときだけ。ble_stream.cpp）。
    // 即時に効き（切ったら今出している字幕も消える）、NVS `sub_speech` / `sub_song` に保存して再起動後も使う（既定はどちらも入）。
    // 長さ違い・0/1 以外・字を出せないとき（font 区画が無い・読めない）は BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN で拒否して何も変えない。通ったら STATUS [0xA4] で今の値を返す（保存に失敗したら元に戻し、元の値を返す）。
    // AtomS3R・EchoS3R の既定のビルドは受けない（字幕のコードを持たず、拒否する。STATUS 0xA4 も出さないので、設定の画面は字幕の節を出さない）。
    NK_CTRL_SUBTITLE         = 0x35,
    // DLS-331: 聞き取りのマイクの感度（StackChan のビルドだけ）。[0x36][level:u8 0..6], exactly 2B。段の表は mic_gain.h（0 = M5Unified の既定 33 dB・等倍〜6 = +18.5 dB、既定 4 = +14 dB）。
    // 通ったら NVS `mic_gain` に保存し、STATUS [0xA7] で今の値を返す（保存に失敗したら元に戻して拒否し、元の値を返す）。次にマイクを開くとき（聞き取りの開始・待受に戻るとき）から効く。
    // 長さ違い・範囲外は BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN で拒否して何も変えない。AtomS3R・EchoS3R の既定のビルドは受けない（拒否する。0xA7 も出さないので、画面は欄を出さない）。
    NK_CTRL_MIC_GAIN         = 0x36,
    // DLS-336: 物語（intent 20）の返事を、聞き取らずに試しに話す。[0x37][index:u8 0..kListenStoryCount-1], exactly 2B。
    // 本体の声の言語（nk_tts_lang_en）で listen_messages.h の index 番目の物語を、「おはなし」と同じ流れ（前置き → 間 → 題名 → 本文。DLS-338）で話す。
    // 長さ違い・範囲外は BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN、モデルの書き込み中・発話中・聞き取り中などで受け付けないときは BLE_ATT_ERR_UNLIKELY で拒否する。聞き取りの「直前の話」は変えない。全機種で受ける。
    NK_CTRL_STORY_SAY        = 0x37,
};

// STATUS characteristic (notify) のオペコード
enum {
    NK_STATUS_MARKER       = 0x84,  // [0x84][marker_id:u32][seq:u32][t_us:u32]
    NK_STATUS_STATE        = 0x85,  // [0x85][streaming:u8][odr_hz:u16][dropped_pkts:u32]
    NK_STATUS_BEEP         = 0x86,  // [0x86][seq:u32][t_us:u32][freq1:u16][total_ms:u16]
    NK_STATUS_MOTION       = 0x87,  // [0x87][event_id:u8][seq:u32][t_us:u32]
    // 専用設定画面が接続時点の検出状態を表示するスナップショット。
    // [0x88][detector_state:u8][sleeping:u8][imu_suspended:u8][voice_playing:u8][seq:u32]
    NK_STATUS_DETECTOR_STATE = 0x88,
    // DLS-105: [0x94][posture:u8][angle_cdeg:u16 LE][seq:u32 LE]
    // posture: 0=基準待ち, 1=起立, 2=寝姿勢
    NK_STATUS_POSTURE       = 0x94,
    NK_STATUS_SWAP_NOD_TILT = 0x95, // [0x95][enabled:u8]
    // [0x89][event:u8][motion_seq:u32 LE][delivery:u8][part:u8][total:u8][UTF-8 chunk]
    // delivery: 0=silent, 1=voice request accepted, 2=voice request rejected.
    NK_STATUS_MOTION_SPEECH = 0x89,
    // DLS-136: 14B, fits the default ATT payload. Labels follow word23_intents.json.
    // [0x8A][event:u8][seq:u32 LE][intent:u8][reason:u8][raw1:u8][raw2:u8]
    // [score1:u16 LE per mille][score2:u16 LE per mille]
    // intent: 0..17, 255=not accepted; reason: 0=accepted, 1=silence, 2=confidence, 3=failure.
    // stt32: raw1=accepted product id (else 255), raw2=255 (unavailable).
    NK_STATUS_INTENT        = 0x8A,
    // P5-4: 音声設定通知
    NK_STATUS_VOICE_CFG_ITEM = 0x90, // [0x90][idx:u8][total:u8][action_key_null_term][text_null_term]
    NK_STATUS_VOICE_VOL      = 0x91, // [0x91][volume:u8] (DLS-021: 現在の音量通知)
    // 名前は既定 ATT payload (20B) に収めるため 16B ごとに分割する。
    NK_STATUS_NAME           = 0x92, // [0x92][part:u8][total:u8][utf8_name_chunk]
    NK_STATUS_NAME_RESULT    = 0x93, // [0x93][op:u8][esp_err_t:u32 LE]
    NK_STATUS_TIME_RESULT    = 0x96, // [0x96][esp_err_t:u32 LE][local_ms:i64 LE] (-1 if rejected)
    // DLS-222: [0x97][esp_err_t:u32 LE] + 2 日 × [year:u16 LE][month][day][code][tmax:i8][tmin:i8] + [place_len:u8][place]
    //   成功は受理した内容そのまま（20 + place_len B、最大 68 B）。失敗は日付以降がすべて 0 で place_len = 0（20 B）。
    //   画面は送った内容との一致を見て保存を確認する（DLS-129）。
    NK_STATUS_WEATHER_RESULT = 0x97,
    // DLS-222: [0x98] + 2 日 × ([known:u8][year:u16 LE][month][day][code][tmax:i8][tmin:i8]) + [place_len:u8][place]
    //   18 + place_len B（最大 66 B）。未知の日は known = 0 で以降の 7 B も 0。今日・明日のどちらも未知なら place_len = 0（18 B）。
    //   通知の長さが ATT の MTU - 3 を超えると NimBLE が黙って切り詰める（RESULT・STATE の最大 68 B は MTU 71 以上で全体が届く）。
    //   切り詰められた通知は長さが合わず、画面は捨てて「確認できない」と示す。
    NK_STATUS_WEATHER_STATE  = 0x98,
    // 0x99 は声モデルの通知だった（DLS-150 で廃止）。再利用しない
    // direction: 0=forward/hrf, 1=back/hrb, 2=right/hrr, 3=left/hrl.
    // Success means full-frame TX completed, not a target-device acknowledgment.
    NK_STATUS_IR_RESULT      = 0x9A, // [0x9A][direction:u8][request:u32 LE][esp_err_t:u32 LE], 10B
    // 0x9B は聞き取った方向の IR 自動送信の現在設定だった（認識モードに置き換え、stt32 DLS-1082）。再利用しない
    NK_STATUS_LISTEN_MODE    = 0x9C, // [0x9C][mode:u8 0=ぬいぐるみ/1=おもちゃ], 2B（変更後と STATUS 購読開始時に通知）
    NK_STATUS_IR_PIN         = 0x9D, // [0x9D][pin:u8], 2B; changed and STATUS subscription
    // DLS-221: [0x9E][limiter:u8 0/1][eq:u8 0/1][eq_cut_db:u8 0..10], 4B。設定の変更後と、音量と同じく CFG_LOAD / NAME_LOAD / CFG_SAVE の後に通知
    NK_STATUS_VOICE_DSP      = 0x9E,
    // DLS-223: [0x9F][rate_x100:u8 70..150], 2B。話す速さの設定の変更後と、STATUS 購読開始時、音量・DSP と同じく CFG_LOAD / NAME_LOAD / CFG_SAVE の後に通知
    NK_STATUS_VOICE_RATE     = 0x9F,
    // DLS-250: [0xA0][enabled:u8 0/1], 2B。サーボの今の設定。変更後と STATUS 購読開始時、CFG_LOAD / NAME_LOAD の後（ir_pin の 0x9D と同じ場所）に通知する。
    // NVS に ir_pin=1 とサーボ有効が両方あったときは、起動時にサーボを無効扱いにするので、ここは 0 で届く。
    NK_STATUS_SERVO          = 0xA0,
    // DLS-254: [0xA1][enabled:u8 0/1], 2B。瞬きに合わせて動く設定（CTRL 0x2B）の今の値。変更後と STATUS 購読開始時、CFG_LOAD / NAME_LOAD の後（0xA0 の次）に通知する。
    // 保存に失敗して元の値に戻したときも、その値を返す。
    NK_STATUS_SERVO_BLINK    = 0xA1,
    // DLS-258: 歌の命令の結果。[0xA2][op:u8][ok:u8 0/1][reason:u8][line:u16 LE][bytes:u16 LE][message:UTF-8 NUL 終端]
    //   op = NK_SONG_OP_*、reason = NK_SONG_OK（成功のとき）か NK_SONG_ERR_*。line = 読めなかった行（1 起点。ためた曲の中の行。特定できない・該当しないときは 0）、
    //   bytes = 命令の後のためた曲の大きさ（改行を含む B）、message = 端末の解析器が返す理由（BAD_SONG のときだけ。ほかは空 = NUL だけ）。
    //   9 B（message が空）〜 104 B（message は NUL を含めて NK_SONG_MESSAGE_BYTES = 96 B まで）。MTU - 3 を超える通知は NimBLE が黙って切り詰める
    //   （最大 104 B は MTU 107 以上で全体が届く）。NUL の無い通知は切り詰められたもので、画面は message を捨てて先頭の 8 B（op〜bytes）だけを使う。
    NK_STATUS_SONG_RESULT    = 0xA2,
    // DLS-258: 曲の一覧の 1 件。[0xA3][idx:u8][total:u8][id:u8 0..5][flags:u8][bytes:u16 LE][title:UTF-8 NUL 終端]
    //   total = 一覧の曲の数（本体の 3 曲は必ず載るので 3〜6）、idx = 0 起点の通し番号（id の昇順 = 本体の曲、足した曲の順）、id = 曲の番号（消す・戻す・歌うの命令が同じ番号で指す）、
    //   flags = NK_SONG_ITEM_*（bit0 = 消してある本体の曲、bit1 = 読めない足した曲）、bytes = 曲の大きさ（本体の曲はアプリに入っているテキストの大きさ）、title = title= の値（無ければ空）。
    //   1 件ずつ、NK_STATUS_VOICE_CFG_ITEM と同じ形で届く（8〜55 B。MTU - 3 を超える通知は NimBLE が黙って切り詰める）。曲の置き場が使えないときは [0xA3][0][0] の 3 B だけ。
    NK_STATUS_SONG_ITEM      = 0xA3,
    // 字幕の入切の今の値（nonkiai-stackchan-dev DLS-095 の移し。DLS-284）。[0xA4][speech:u8 0/1][song:u8 0/1], 3B。字幕の入切（CTRL 0x35）の今の値。
    // 送るのは StackChan のビルド（NK_BOARD_STACKCHAN。字を出せるときだけ）: 変更後（保存に失敗したときは元の値）と STATUS 購読開始時、CFG_LOAD / NAME_LOAD の後（0xA1 の次）に通知する。
    // AtomS3R・EchoS3R の既定のビルドは送らない（画面は、これが届いたときだけ字幕の設定を出す）。
    NK_STATUS_SUBTITLE       = 0xA4,
    // DLS-280: つないだ本体の機種。[0xA5][board:u8], 2B。board = NK_BOARD_*（下）。STATUS の購読を始めたときに 1 回だけ通知する（機種は変わらないので、変更後の通知は無い。
    // CFG_LOAD / NAME_LOAD の後にも送らない）。値は、起動時に M5.getBoard() が実際に決めた機種（board.cpp の nk_board_kind）。アプリのイメージが想定する機種の族の目印
    // NKBOARD1<kind>（app_board_kind.c）とは別で、USB の書き込み画面は目印を（書く前に、別の機種向けのアプリを断る）、設定の画面はこの通知を（機種で項目を出し分ける）読む。
    // 0xA5 を送らない旧いファームと、board = NK_BOARD_UNKNOWN の本体では、設定の画面は今までの出し分け（サーボの節は出す・字幕の節は 0xA4 が届いたときだけ出す）のままにする。
    // 長さ違いの通知は画面が無視する。StackChan のビルド（Kconfig の NK_BOARD_STACKCHAN。DLS-281）も、同じ番号・同じ形・同じ送り方（ble_stream.cpp の nk_ble_notify_board）で NK_BOARD_STACKCHAN（3）を送る。
    NK_STATUS_BOARD          = 0xA5,
    // DLS-315: 声の言語。[0xA6][lang:u8], 2B。lang = NK_LANG_*（下）。STATUS の購読を始めたときに 1 回（0xA5 の次）と、起動時に TTS の初期化で言語が決まったときに通知する
    // （声は書き込みで替わり、書き込みの後は再起動するので、ほかに変わる時は無い）。言語は書いた重みの語彙で決まる（語彙 85 = 英語、ほか = 日本語。nk_tts_lang_en）。
    // 重みを開けず TTS が使えないとき（言語が決まらない）は NK_LANG_UNKNOWN を送る。0xA6 を送らない旧いファームと UNKNOWN では、設定の画面は日本語の既定の文を使う。長さ違い・範囲外は画面が無視する。
    NK_STATUS_LANG           = 0xA6,
    // DLS-331: 聞き取りのマイクの感度の今の段。[0xA7][level:u8 0..6], 2B。送るのは StackChan のビルドだけ: 変更後（保存に失敗したときは元の値）と STATUS 購読開始時、
    // CFG_LOAD / NAME_LOAD の後（字幕の 0xA4 の次）に通知する。
    NK_STATUS_MIC_GAIN       = 0xA7,
};

// DLS-315: STATUS [0xA6] の lang。言語を足すときは末尾に足し、既存の番号は変えない。
enum {
    NK_LANG_UNKNOWN = 0,  // 決まらない（TTS が使えない）
    NK_LANG_JA      = 1,  // 日本語の声
    NK_LANG_EN      = 2,  // 英語の声（語彙 85）
};

// DLS-280: STATUS [0xA5] の board。機種を足すときは末尾に足し、既存の番号は変えない（画面は知らない番号を NK_BOARD_UNKNOWN と同じに扱う）。
enum {
    NK_BOARD_UNKNOWN   = 0,  // 決められない（M5.getBoard() が下のどれでもない）。画面は今までの出し分けにする
    NK_BOARD_ATOMS3R   = 1,  // AtomS3R（+ Echo Base）。M5 の board_M5AtomS3R。目印の kind は atoms3r
    NK_BOARD_ECHOS3R   = 2,  // EchoS3R。M5 の board_M5AtomVoiceS3R。同じアプリが載るので、目印の kind は atoms3r
    NK_BOARD_STACKCHAN = 3,  // StackChan。M5 の board_M5StackChan。このリポジトリの StackChan のビルド（DLS-281）が送る。目印の kind は stackchan
    // 4 は空ける（Cardputer 対応の提案 kabayan/nonkiai#1 が NK_BOARD_CARDPUTER = 4 を使うので、番号がぶつからないように）
    NK_BOARD_STOPWATCH = 5,  // StopWatch。M5 の board_M5StopWatch。StopWatch のビルド（Kconfig の NK_BOARD_STOPWATCH）が送る。目印の kind は stopwatch
};

// DLS-280: アプリのイメージの機種の目印。"NKBOARD1" + kind + NUL を `.rodata_custom_desc` に置く（NKFLAGS1・NKSTT32* と同じ置き方。firmware/main/app_board_kind.c）。
// kind は、そのビルドが想定する機種の族（小文字の英数字だけ、1〜32 文字）。既定のビルドのアプリは "atoms3r"（AtomS3R と EchoS3R で同じアプリ。フラッシュ 8 MB）、
// StackChan のビルド（DLS-281）のアプリは "stackchan"（フラッシュ 16 MB）。USB の書き込み画面は、書くアプリと端末に残るアプリの先頭 4 KB からこれを読み、違う kind なら消す前に断る。
// 端末のアプリに目印が無いとき（古い版・空）は、端末のフラッシュの大きさと、書くアプリの kind が想定する大きさを照らす。
// これは BLE の線の仕様ではなくアプリのイメージの中身なので、定義はここに置かない（番号の予約と同じ場所に説明だけを書く）。

// DLS-258: 歌の命令の op（STATUS [0xA2] の op）と理由。追加した曲の上限は端末の NVS と画面の双方で同じ値を使う。
#define NK_SONG_MAX_BYTES 1536       // 1 曲の大きさの上限（改行を含む B）。保存した曲と、ためる場所の上限
#define NK_SONG_LINE_MAX 150         // CTRL [0x2D] の 1 行の上限（B。sing32 の send_song.py の LINE_MAX と同じ）
#define NK_SONG_MAX_ADDED 3          // 保存できる曲の数（本体に入っている 3 曲とは別）
#define NK_SONG_PRESET_COUNT 3       // 本体に入っている曲の数（id 0〜2）
#define NK_SONG_ID_COUNT 6           // 曲の番号の数（本体の曲 + 足した曲の上限。id は 0〜5）。一覧の最大件数
#define NK_SONG_MESSAGE_BYTES 96     // 結果の message（NUL を含む）
#define NK_SONG_TITLE_BYTES 48       // 一覧の title（NUL を含む）
enum {
    NK_SONG_OP_CLEAR = 1, NK_SONG_OP_ADD = 2, NK_SONG_OP_TRY = 3,
    NK_SONG_OP_STOP = 4, NK_SONG_OP_SAVE = 5, NK_SONG_OP_DELETE = 6,
    NK_SONG_OP_PLAY = 7, NK_SONG_OP_RESTORE = 8,
};
enum {
    NK_SONG_OK = 0,
    NK_SONG_ERR_BUSY = 1,         // 歌っている・話している・聞き取り中・モデル書き込み中などで、今はできない
    NK_SONG_ERR_TOO_BIG = 2,      // 1 曲 NK_SONG_MAX_BYTES を超える（足さない。ためた曲はそのまま）
    NK_SONG_ERR_BAD_SONG = 3,     // 曲として読めない（line = 読めなかった行、message = 理由）。行に NUL・改行が入っているときも。PLAY では、足した曲が読めない（line = 0）
    NK_SONG_ERR_FULL = 4,         // 保存した曲がもう NK_SONG_MAX_ADDED 曲ある
    NK_SONG_ERR_NO_SUCH = 5,      // その番号の曲に、その命令を受けられる状態が無い（足した曲の番号が空・本体の曲が消してある〔PLAY・DELETE〕・消していない〔RESTORE〕）
    NK_SONG_ERR_EMPTY = 6,        // ためた曲が空
    NK_SONG_ERR_STORAGE = 7,      // NVS を読み書きできない（空きが足りないときも）
    NK_SONG_ERR_NOT_SINGING = 8,  // 止めるとき歌っていなかった
    NK_SONG_ERR_START = 9,        // 歌い出せない（声が使えない・命令の待ち行列がいっぱい）
    NK_SONG_ERR_LAST_SONG = 10,   // 消そうとした曲が、歌える最後の 1 曲（消すと「歌って」で歌う曲が無くなる）
    NK_SONG_ERR_OTHER_LANG = 11,  // 曲の言語（lang=en の行があれば英語、無ければ日本語）が声の言語と違う（PLAY。DLS-314）
};
// 一覧 [0xA3] の flags
enum {
    NK_SONG_ITEM_DELETED = 0x01,     // 消してある本体の曲（「歌わない」印がある。「歌って」の候補にならない・選んで歌えない。戻せる）
    NK_SONG_ITEM_UNREADABLE = 0x02,  // 読めない足した曲（起動時に解析器で読めなかった。「歌って」の候補にならない・選んで歌えない。消せる）
};

enum {
    NK_NAME_OP_SET         = 1,
    NK_NAME_OP_SAVE        = 2,
    NK_NAME_OP_LOAD        = 3,
    NK_NAME_OP_CONFIG_SAVE = 4,
};

#define NK_NAME_NOTIFY_CHUNK_BYTES 16
#define NK_SPEECH_NOTIFY_CHUNK_BYTES 11
// DLS-222: 天気の返事（東京で約 210 B、場所 48 B・気温が int8 の全域の最長で 381 B）まで届ける（旧 127）。返事の領域
// kListenReplyBytes（384、NUL を含む）に合わせる。11 B ずつ分けるので最大 35 個の通知になる（画面の receiveSpeech も同じ上限）。
#define NK_SPEECH_TEXT_MAX_BYTES 383

// モデル専用 characteristic（既存 CTRL / STATUS の形は変えない）。
// MODEL a1b20005: read=JSON、write=下記コマンド。整数はすべて LE。
// MODEL_STATE a1b20006: read / notify、常に 20 B。
// [version:u8][state:u8][error:u8][op:u8][session:u32][next:u32][size:u32][request:u32]
// next は処理済みの次の offset（先頭 4 B は照合まで RAM に保留）。
// SHA-256 本体は MODEL の JSON で読む。
// 版 2（DLS-159）: BEGIN に書き込み先（target）を足し、PROBE（書く前の照合）を足した。
// 版 1 の画面は protocol != 1 で止まり、版 2 の画面は protocol != 2 で止まる（黙って別の領域へ書かない）。
#define NK_MODEL_WIRE_VERSION 3
#define NK_MODEL_PACKET_BYTES 244
#define NK_MODEL_DATA_HEADER_BYTES 9
#define NK_MODEL_DATA_BYTES (NK_MODEL_PACKET_BYTES - NK_MODEL_DATA_HEADER_BYTES)
#define NK_MODEL_WINDOW_CHUNKS 8
#define NK_MODEL_STATE_BYTES 20
enum {
    NK_MODEL_BEGIN = 1,  // [op][session:u32 !=0][size:u32][sha256:32B][target:u8] = 42B。41B（target 無し）は拒否
    NK_MODEL_DATA = 2,   // [op][session:u32][offset:u32][data:1..235B]
    NK_MODEL_END = 3,    // [op][session:u32]、Flash を読み直して照合
    NK_MODEL_ABORT = 4,  // [op][session:u32]
    NK_MODEL_REBOOT = 5, // [op][session:u32]、同じ session の照合成功時だけ
    NK_MODEL_QUERY = 6,  // [op][session:u32][request:u32]、キューの処理完了位置を返す
    // [op][session:u32][model_sha256:32B][k:f64][center_hz:f64][lo_hz:f64][hi_hz:f64][tau_ms:f64][vnoise:f32] = 81B
    // 声ごとの値。END の照合成功後・REBOOT 前に同じ session で送る。sha256 が書いたモデルと違う・値が範囲外なら拒否。
    // model 領域の最後の 4 KB セクタに記録する（BEGIN で消えるので、モデルを書き直せば必ず消える）。
    NK_MODEL_PARAMS = 7,
    // [op][request:u32 !=0][target:u8][bytes:u32] = 10B。書き込み先の先頭 bytes の SHA-256 を計算し、MODEL の JSON の
    // probe に置く。書き込み前の「同じなら書かない」用。書き込みの最中（ERASING〜VERIFYING）は ERR_BUSY。
    // 通知は op=8、request に同じ値が入る。session は触らない（直前の書き込みの状態は変わらない）。
    NK_MODEL_PROBE = 8,
};
enum {
    NK_MODEL_TARGET_MODEL = 0,  // model 領域（subtype 0x40）。末尾 4 KB は声の値の記録
    NK_MODEL_TARGET_DICT = 1,   // dict 領域（subtype 0x41）。全域が辞書
};
enum {
    NK_MODEL_IDLE, NK_MODEL_ERASING, NK_MODEL_RECEIVING, NK_MODEL_VERIFYING,
    NK_MODEL_VERIFIED, NK_MODEL_ABORTED, NK_MODEL_FAILED, NK_MODEL_RESTARTING,
};
enum {
    NK_MODEL_OK, NK_MODEL_ERR_PACKET, NK_MODEL_ERR_SIZE, NK_MODEL_ERR_BUSY,
    NK_MODEL_ERR_SESSION, NK_MODEL_ERR_ORDER, NK_MODEL_ERR_FLASH,
    NK_MODEL_ERR_HASH, NK_MODEL_ERR_INCOMPLETE, NK_MODEL_ERR_TIMEOUT,
    NK_MODEL_ERR_DISCONNECTED, NK_MODEL_ERR_CANCELLED, NK_MODEL_ERR_NOT_VERIFIED,
    NK_MODEL_ERR_TARGET,  // 書き込み先が不正・その領域が無い・その先に使えない操作（PARAMS）・辞書の形ではない
};

typedef struct __attribute__((packed)) {
    int16_t ax, ay, az;  // accel ADC (±8g full scale)
    int16_t gx, gy, gz;  // gyro  ADC (±2000dps full scale)
    int16_t mx, my, mz;  // mag   ADC (BMM150、30Hz 更新の最新値ラッチ)
} nk_sample_t;

NK_WIRE_STATIC_ASSERT(sizeof(nk_sample_t) == NK_SAMPLE_BYTES, "nk_sample_t must be 18 bytes");

typedef struct __attribute__((packed)) {
    uint32_t seq_start;  // 先頭サンプルの通し番号
    uint32_t t_us;       // 先頭サンプルの esp_timer 下位 32bit (µs)
    uint16_t odr_hz;     // 実際に設定されている accel ODR
    uint8_t  n;          // 本パケットのサンプル数
} nk_pkt_header_t;

NK_WIRE_STATIC_ASSERT(sizeof(nk_pkt_header_t) == NK_PKT_HEADER_BYTES, "nk_pkt_header_t must be 11 bytes");
