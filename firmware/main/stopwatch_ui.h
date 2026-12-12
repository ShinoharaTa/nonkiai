#pragma once

// StopWatch のビルド（Kconfig の NK_BOARD_STOPWATCH）だけが持つ: 画面の上下の向き（重力に合わせて 0° / 180°）と、ミュート。
// AtomS3R・EchoS3R の既定のビルドと StackChan のビルドは、このファイルの中身も stopwatch_ui.cpp も入れない
// （宣言も CONFIG_NK_BOARD_STOPWATCH の中だけ。呼び出し側も同じ条件の中だけ）。
//
// 上下の向き: StopWatch は、手に持つとボタン（KEY A / KEY B）が上、ストラップで首や鞄から下げるとボタンが下になる。
//   加速度（BMI270 の生値）の画面の縦の成分を見て、下げた向きのときだけ画面を 180° 回す。平らに置いたとき・横向きのときは、直前の向きのまま。
//   しきい値は ±0.40 g（水平から約 24°）で、反対側のしきい値を 0.5 秒続けて超えたときだけ切り替える（揺れや一瞬の傾きでは切り替えない）。
// ミュート: KEY B の短押しで切り替える。M5.Speaker のチャンネルの音量を 0 にするだけで、音量の設定（NVS の vol・「上」「下」の聞きとり）には触らない。
//   聞きとり・合成・口の動きはそのまま続き、音だけが出ない。状態は NVS（名前空間 nk_sw、キー mute）に保存し、再起動の後も続く
//   （起動のあいさつを必ず話すファームなので、静かな場所で再起動しても鳴らないように）。ミュートの間は、画面の下に印を出す。

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#if CONFIG_NK_BOARD_STOPWATCH

#ifdef __cplusplus
extern "C" {
#endif

// nk_board_init() の直後（IMU のサンプラが動き出す前）に 1 回呼ぶ。
// 加速度を 1 回読んで起動画面の向きを決め、NVS のミュートを読んで効かせる（nvs_flash_init() が済んでいること）。
void nk_sw_init(void);

// ---- 上下の向き ----
// サンプラ（imu_sampler.cpp）が加速度の生値を読むたびに渡す（±8 g、4096 LSB/g）。atomic に置くだけなので、どのタスクから呼んでもよい。
void nk_sw_note_accel(int16_t ax, int16_t ay, int16_t az);
// main のループが周期（50 ms）ごとに呼ぶ。向きを切り替えたら true。新しいサンプルが来ていない間（発話・合図音で IMU を止めている間）は、向きを保つ。
bool nk_sw_orientation_step(uint32_t now_ms);
// 画面を 180° 回すか（首・鞄から下げた向き = KEY A / KEY B が下）。
bool nk_sw_flipped(void);

// ---- ミュート ----
bool nk_sw_muted(void);
// 切り替えて NVS に保存し、新しい状態を返す（KEY B の短押し）。
bool nk_sw_toggle_mute(void);
// save = false なら NVS に書かない（シリアルの mute 0 / mute 1 の試験用）。
void nk_sw_set_mute(bool muted, bool save);
// ミュートの印を、今の画面の向きの下端に描く。main のループが、顔・オーブを描いた後に呼ぶ。
// force: 画面を消した直後（描き直す）。状態が変わっていなければ何もしない。ミュートを解いた直後は、音が出る印を 1.5 秒だけ出して消す。
void nk_sw_draw_overlay(uint32_t now_ms, bool force);

#ifdef __cplusplus
}
#endif

#endif  // CONFIG_NK_BOARD_STOPWATCH
