#pragma once

#include <stdbool.h>
#include <stdint.h>

// CONFIG_NK_BOARD_STOPWATCH（下の nk_board_base_rotation）。ホスト試験は sdkconfig.h を持たない（未定義 = 既定のビルドの枝）ので、あるときだけ読む
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif

#ifdef __cplusplus
extern "C" {
#endif

// M5Unified を初期化する (M5.begin)。IMU とスピーカーの両方が M5.config を通るため、
// 個々のサブシステムではなくここで一度だけ呼ぶ。
//
// 呼ぶ順序: nk_ble_init() の後、nk_imu_init() / nk_audio_init() の前。
// (notif DLS-190: BLE controller は内部 DRAM の連続ブロックを要求する。M5.begin は
//  M5GFX を含む重い初期化なので、BLE init より前に置くと GATT discovery が壊れる)
void nk_board_init(void);

// 載っている部品の有無。機種名ではなく、M5.begin() が実際に見つけた部品で
// nk_board_init() の中で一度だけ決め、以後は読むだけ。nk_board_init() より前は両方 false。
//   AtomS3R + Echo Base: 画面あり / IMU あり
//   EchoS3R            : 画面なし / IMU なし
//   StackChan          : 画面あり / IMU あり（StackChan のビルド。DLS-281。実機の起動ログ 2026-12-08: display=1 imu=1、M5GFX は ILI9342E を見つけ、BMI270 は 0x69。
//                        画面の寸法 320x240 は M5GFX の想定で、このアプリでは測っていない。字幕・顔の拡大は手順 3）
//   StopWatch          : 画面あり（円形 466x466） / IMU あり（StopWatch のビルド。BMI270 は 0x68）
bool nk_board_has_display(void);
bool nk_board_has_imu(void);

// つないだ機種（wire_format.h の NK_BOARD_*。DLS-280）。M5.begin() の後の M5.getBoard() から nk_board_init() の中で一度だけ決め、以後は読むだけ。
// AtomS3R → NK_BOARD_ATOMS3R、EchoS3R（board_M5AtomVoiceS3R）→ NK_BOARD_ECHOS3R、StackChan（board_M5StackChan。DLS-281）→ NK_BOARD_STACKCHAN、
// StopWatch（board_M5StopWatch）→ NK_BOARD_STOPWATCH、それ以外は NK_BOARD_UNKNOWN。
// nk_board_init() より前も NK_BOARD_UNKNOWN。StackChan のビルド（CONFIG_NK_BOARD_STACKCHAN）は、M5.getBoard() が StackChan でなければ nk_board_init() の中で abort する
// （StopWatch のビルド〔CONFIG_NK_BOARD_STOPWATCH〕も同じく、StopWatch でなければ abort する）。
// BLE の STATUS 0xA5 が、購読を始めたときにこの値を 1 回送る（画面が機種で項目を出し分ける）。
uint8_t nk_board_kind(void);

// ES8311 (マイク・スピーカーのコーデック) が載っている I2C のピン。コーデックのレジスタを
// 触るとき、I2C port1 を一時的にここへ切り替える。
//   AtomS3R + Echo Base: 外部バス SDA38 / SCL39
//   EchoS3R            : 内部バス SDA45 / SCL0
//   StackChan          : ES8311 は無い（-1。スピーカーは AW88298、マイクは ES7210 で、どちらも M5Unified が設定する。DLS-281）
//   StopWatch          : 内部バス SDA47 / SCL48（タッチ・IMU・RTC・電源と同じバス。M5Unified の In_I2C がいつもこのピンなので、切り替えは起きない）
// nk_board_init() より前は Echo Base の値を返す。
int nk_board_codec_sda(void);
int nk_board_codec_scl(void);

// ES8311 のレジスタを 1 つ読む／書く（DLS-221: 声の DAC 音量 REG32 を Speaker.begin() の後で書き直す）。
// I2C port1 を codec のピンへ一時的に切り替える（voice_listen の configure_codec と同じ。同じピンなら何もしない）。
// 呼ぶ前に IMU を止めて idle を待つこと（imu_sampler の nk_imu_suspend + nk_imu_wait_idle。EchoS3R は IMU なしで不要）。
// write は書いた後に読み直し、*read_back に入れる（NULL 可）。書き込みと読み直しの両方が成功したときだけ true。
// 書き込み自体が成功したかは *wrote に入る（NULL 可）。*wrote = true で戻り値が false は「書けたが読み戻せなかった」で、
// レジスタの実際の値は分からない（新しい値になっているかもしれない）。呼び出し側は、読み直して確かめられるまで旧い値を前提にしないこと。
// StackChan のビルドは ES8311 が無いので、どちらも I2C に触れず false を返す（*wrote = false）。呼び出し側（voice_player.cpp の dsp_reconcile）も、その枝では呼ばない。
bool nk_board_codec_read_reg(uint8_t reg, uint8_t *value);
bool nk_board_codec_write_reg(uint8_t reg, uint8_t value, uint8_t *read_back, bool *wrote);

// 画面の基準の向き（M5.Display.setRotation に渡す値）。AtomS3R・StackChan は今までどおり 1、StopWatch のビルドは 0（ボタン KEY A / KEY B が上）。
// AtomS3R・StackChan は、表示スタイルの 90° 刻みの回転（display_style.h）をこの値に足す。StopWatch は、顔を出した後は画面の回転をこの値に固定し、
// 本体の傾きに合わせて絵のほうを回す（stopwatch_ui.h）。起動画面だけ、起動時の傾きの最寄りの 90° 刻みをこの値に足す。
// ビルドの種類だけで決まる定数（既定のビルドと StackChan のビルドは、今までの即値 1 と同じコードになる）。
static inline uint8_t nk_board_base_rotation(void)
{
#if CONFIG_NK_BOARD_STOPWATCH
    return 0;
#else
    return 1;
#endif
}

#ifdef __cplusplus
}
#endif
