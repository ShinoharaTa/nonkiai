#pragma once

// StopWatch のビルド（Kconfig の NK_BOARD_STOPWATCH）だけが持つ: 画面の向き（重力に合わせて連続の角度）、マイクミュート、円形の画面の印と起動画面、
// ボタンの操作の受け渡し、画面のタッチ（声を止める・音量と明るさの調整）。
// AtomS3R・EchoS3R の既定のビルドと StackChan のビルドは、このファイルの中身も stopwatch_ui.cpp も入れない
// （宣言も CONFIG_NK_BOARD_STOPWATCH の中だけ。呼び出し側も同じ条件の中だけ）。
//
// 画面の向き: StopWatch は、手に持つとボタン（KEY A / KEY B）が上、ストラップで首や鞄から下げるとボタンが下になり、その間の傾きもとる。
//   画面の回転（setRotation の 90° 刻み）は固定し、顔・オーブ・印を画面の中心のまわりに回して、どの傾きでも重力に対して正立させる。
//   加速度（BMI270 の生値）の画面の面内の成分から角度を求め、低域通過・不感帯（±12°）・ヒステリシスを入れる。平らに置いたとき（面内の成分が小さい）は、
//   直前の角度のまま。角度が変わるときは、表示の角度を目標へ数フレームかけて寄せる（滑らかに回る）。数値は stopwatch_ui.cpp の先頭。
//   表示スタイルの 90° 刻み（Face90 / 180 / 270。display_style.h）は、この角度に足す。起動画面は文字なので、最寄りの 90° 刻みで出す。
// マイクミュート: KEY B の短押しで切り替える。入れている間は、起動語（のんきちゃん）の待受をやめてマイクを閉じる（voice_listen.cpp の待受が
//   nk_sw_mic_muted を見て、入らない・出る）。音は今までどおり出る（返事・驚きの声・合図音）。KEY A の短押し（対話を始める）は、押した 1 回だけ
//   マイクを開いて聞きとるので、マイクミュートの間も使える。状態は NVS（名前空間 nk_sw、キー micmute）に保存し、再起動の後も続く。
//   マイクミュートの間は、顔の下（縁の近く）にマイクに斜線の印を出し、画面のいちばん外の縁を細い暗い赤の輪にする（切り替えた直後の 1.5 秒だけ少し明るく）。
// 聞いている印: 顔の表示スタイルで聞きとっている間（合図音「ピポ」の後、録って判定している間）、顔の左右の縁に緑の弧（耳）を出す。
//   オーブの表示スタイルは、オーブの色（緑）がその印。
// 操作の要求: 対話を始める（KEY A の短押し・シリアルの talk）と、驚きの声の試し（シリアルの surprise）は、旗を立てるだけ。
//   対話は main のループが、驚きはサンプラ（imu_sampler.cpp）が取り出して行う。
// 画面のタッチ: 話している・歌っている最中に触れると、その声を止める。そうでないときのタップ（触れて、動かさずに離す）で、音量と明るさの調整の表示
//   （顔の右に音量の縦の弧、顔の上に明るさの横の弧）が出る。出ている間だけ、上下のスワイプで音量（0〜200）、左右のスワイプで明るさ（20〜255。0 にはしない）が変わる。
//   上下・左右は、表示の向きで見た向き。もう 1 回タップするか、4 秒触らなければ閉じる。値は指を離したときに NVS に保存する
//   （音量は声の設定と同じ場所。明るさは名前空間 nk_sw、キー bright。次の起動で nk_sw_init が効かせる）。

#include <stdbool.h>
#include <stdint.h>

#include "sdkconfig.h"

#if CONFIG_NK_BOARD_STOPWATCH

#ifdef __cplusplus
extern "C" {
#endif

// nk_board_init() の直後（IMU のサンプラが動き出す前）に 1 回呼ぶ。
// 加速度を 1 回読んで最初の角度（起動画面の向き）を決め、NVS のマイクミュートと明るさを読む（nvs_flash_init() が済んでいること）。
void nk_sw_init(void);

// ---- 画面の向き ----
// サンプラ（imu_sampler.cpp）が加速度の生値を読むたびに渡す（±8 g、4096 LSB/g）。atomic に置くだけなので、どのタスクから呼んでもよい。
void nk_sw_note_accel(int16_t ax, int16_t ay, int16_t az);
// main のループが周期（50 ms）ごとに呼ぶ。quarter は表示スタイルの 90° 刻み（0〜3。オーブは 0）。
// 表示の角度（nk_sw_view_angle）が前の呼び出しから変わったら true（呼び手は全体を描き直す）。
// 新しいサンプルが来ていない間（発話・合図音で IMU を止めている間）は、目標の角度を保つ（寄せている途中なら、寄せ終わるまでは動く）。
bool nk_sw_orientation_step(uint32_t now_ms, uint8_t quarter);
// 表示の角度（度、0〜360。画面の中心のまわりに時計回り）。顔・オーブ・印は、この角度で回して描く。
float nk_sw_view_angle(void);
// 起動画面の 90° 刻み（0〜3。setRotation の基準に足す）。nk_sw_init で読んだ角度の最寄り。
uint8_t nk_sw_boot_quarter(void);

// ---- 描画（main のループ・draw_face から。main タスクだけ）----
// 1 周期の描画の前後に呼ぶ。force（角度が変わった・表示を切り替えた）なら、画面を消し（起動画面の後の最初の 1 回は全面、以後はマイクミュートの縁を
// 残して内側の円だけ）、全体を 1 回の転送にまとめて、その時間を数える。
// face: 顔の表示スタイルか（時間を「全体の描き直し」として数えるのは顔のときだけ。オーブは [ORB] が数える）。
// end は、10 秒ごとに描画の時間（[FACE] eye / mouth / full / mark の frames・avg・max）をログに出す。
void nk_sw_frame_begin(bool force, bool face);
void nk_sw_frame_end(void);
// マイクミュートの印・聞いている印（耳）・音量と明るさの調整のゲージを描く。顔・オーブを描いた後に呼ぶ。
// force: 画面を消した直後（描き直す）。状態が変わっていなければ何もしない。
// face: 顔の表示スタイル（耳は顔のときだけ）。listening / speaking: nk::orb_state と同じ決め方（話しているが優先）。
void nk_sw_draw_overlay(uint32_t now_ms, bool force, bool face, bool listening, bool speaking);

// ---- 起動画面 ----
// main.cpp の nk_boot_progress / nk_boot_voice_name から（ログと時間の計上は呼び手）。pct は 0〜100 に丸めてあること。
// 初めての呼び出しで画面の向き（nk_sw_boot_quarter）を決めて消す。縁の輪で進み具合、中央に文字。
void nk_sw_boot_progress(const char *label, int pct);
void nk_sw_boot_voice_name(const char *text);

// ---- マイクミュート ----
// どのタスクから読んでもよい（atomic）。true の間、起動語の待受は入らない。
bool nk_sw_mic_muted(void);
// 切り替えて NVS に保存し、新しい状態を返す（KEY B の短押し）。
bool nk_sw_toggle_mic_mute(void);
// save = false なら NVS に書かない（シリアルの micmute 0 / micmute 1 の試験用）。
void nk_sw_set_mic_mute(bool muted, bool save);

// ---- 画面のタッチ ----
// main のループが、M5.update() のたびに呼ぶ（main タスクだけ）。触れて声を止める・タップで調整の表示を出す・スワイプで音量と明るさを変える。
void nk_sw_touch_step(uint32_t now_ms);
// シリアルの試験用（画面に触れずに試す）。旗を立てるだけで、次の nk_sw_touch_step が、本物のタッチと同じ道で行う。
// tap: タップ 1 回。swipe: 画面の中で (dx, dy) 画素（x 右・y 下。画面の座標）動かして離す。brightness: 明るさを value にする（下限より暗くはしない。save で NVS に保存）。
void nk_sw_request_tap(void);
void nk_sw_request_swipe(int dx, int dy);
void nk_sw_request_brightness(int value, bool save);
uint8_t nk_sw_brightness(void);

// ---- 操作の要求 ----
// 対話を始める（KEY A の短押しと同じ）。main のループが nk_sw_take_talk_request で取り出し、聞きとりを始める。
void nk_sw_request_talk(void);
bool nk_sw_take_talk_request(void);
// 驚きの声を 1 回話す（強い G・転がりが当たったのと同じ道。シリアルの試験用）。サンプラが nk_sw_take_surprise_request で取り出す。
void nk_sw_request_surprise(void);
bool nk_sw_take_surprise_request(void);

#ifdef __cplusplus
}

namespace m5gfx { class M5Canvas; }
// draw_face の目・口のスプライト（1 ビット）を、回す前の画面の左上 (x, y) の位置から、表示の角度だけ画面の中心のまわりに回して送る。
// force でなければ、この部分だけを 1 回の転送で送り、t0（描き始め。esp_timer の us）からの時間を目（eyes）・口として数える。
// force のときは nk_sw_frame_begin が転送を 1 回にまとめる。
void nk_sw_push_face_part(m5gfx::M5Canvas *canvas, int x, int y, bool eyes, bool force, int64_t t0);
#endif

#endif  // CONFIG_NK_BOARD_STOPWATCH
