// StopWatch のビルドだけ（main/CMakeLists.txt が NK_BOARD_STOPWATCH のときだけ SRCS に入れる）。説明は stopwatch_ui.h。
#include "stopwatch_ui.h"

#if CONFIG_NK_BOARD_STOPWATCH

#include <atomic>
#include <cmath>
#include <cstring>

#include <M5Unified.hpp>

#include "ble_stream.h"
#include "board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "voice_config.h"
#include "voice_player.h"

namespace {

constexpr char kTag[] = "nk-sw";
constexpr float kDegToRad = 0.017453292519943295f;

// ---- 画面の向き ----
// BMI270 の向き（実機の測定。M5Unified は StopWatch の軸を付け替えない）:
//   画面を上にして平らに置く → az = +1 g。ストラップで下げて（KEY A / KEY B が下）立てる → ax = +1 g。手に持って（ボタンが上）立てる → ax = -1 g。
//   +y は手に持った向きの画面の右（右手系から導いた向き。実機で、横に傾けても顔が正立する向きに回ることを確かめた。2026-12-13）。
// 加速度は「上を向いている軸が +1 g」なので、画面の座標（x 右・y 下）での「上」は (ay, ax)。表示を時計回りに回す角度は
// φ = atan2(ay, -ax)（手に持った向き 0°、下げた向き 180°）。向きの符号は kAngleSign の 1 か所。
constexpr float kAngleSign = 1.0f;
constexpr float kLsbPerG = 4096.0f;            // ±8 g
constexpr float kMinG = 0.7f, kMaxG = 1.3f;    // |a| がこの外（振っている・落としている）のサンプルは、重力の向きとして使わない
constexpr float kFilter = 0.12f;               // 50 ms 周期の 1 次の低域通過（時定数 約 0.4 秒。下げて歩くときの 1 Hz ほどの揺れを 4 割ほどに減らす）
constexpr float kPlaneOn = 0.50f;              // 面内の重力 / |a| がこれを超えたら角度を使う（平置きから約 30°）
constexpr float kPlaneOff = 0.34f;             // これを下回ったら直前の角度を保つ（約 20°。間はヒステリシス）
constexpr float kDeadbandDeg = 12.0f;          // 保っている角度からこれより大きくずれて、
constexpr uint32_t kTrackHoldMs = 250;         // それがこれだけ続いたら、角度を追い始める（揺れの一瞬では追わない）
constexpr float kSettleDeg = 1.5f;             // 追っている間、1 周期の角度の変化がこれ以下で
constexpr uint32_t kSettleMs = 300;            // これだけ続いたら、そこで止まる（その角度をログに出す）
constexpr float kFollow = 0.35f;               // 表示の角度を、1 周期に目標との差のこの割合だけ寄せる（180° を約 0.8 秒）
constexpr float kMaxStepDeg = 30.0f;           // 1 周期に回す最大（これより大きく回すと、跳んだように見える）
constexpr float kSnapDeg = 1.0f;               // 目標との差がこれ以下なら、目標に合わせて止める

// サンプラ → main の受け渡し: [seq:16][ax:16][ay:16][az:16] を 1 つの 64 bit に詰める（3 軸が揃う）。
std::atomic<uint64_t> s_accel{0};
uint16_t s_seen_seq = 0;
bool s_filter_ready = false;
float s_fx = 0, s_fy = 0, s_fz = 0;
bool s_plane_ok = false;
float s_target = 0;             // 目標の角度（度、0〜360）
float s_shown = 0;              // 表示の角度（目標へ寄せていく。度、0〜360）
float s_view = 0;               // s_shown + 90° × quarter（描くときに使う角度）
float s_view_reported = -1;     // 前の nk_sw_orientation_step で返した角度（初めは必ず違う）
bool s_tracking = false;
bool s_over = false;
uint32_t s_over_since_ms = 0, s_settle_since_ms = 0;
float s_last_raw = 0;
uint8_t s_boot_quarter = 0;

float wrap180(float d) { return d - 360.0f * std::floor((d + 180.0f) / 360.0f); }
float wrap360(float d) { return d - 360.0f * std::floor(d / 360.0f); }

// 重力として使えるなら、面内の重力の割合（0〜1）と、その角度（度）を返す。使えない（大きさが 1 g から離れている）なら false。
bool gravity_angle(float ax, float ay, float az, float *plane, float *deg)
{
    const float norm = std::sqrt(ax * ax + ay * ay + az * az);
    if (norm < kMinG * kLsbPerG || norm > kMaxG * kLsbPerG) return false;
    *plane = std::sqrt(ax * ax + ay * ay) / norm;
    *deg = wrap360(std::atan2(kAngleSign * ay, -ax) / kDegToRad);
    return true;
}

// ---- 描画の時間 ----
// [ORB] と同じ形で、10 秒ごとに出す。eye / mouth は目・口だけが変わった周期（描く・回して送る・転送）、
// full は角度が変わった・表示を切り替えたときの全体の描き直し（顔と印。1 回の転送）、mark は印（マイクミュート・耳）だけの描き直し。
enum Stat : uint8_t { kStatEye, kStatMouth, kStatFull, kStatMark, kStatCount };
constexpr const char *kStatName[kStatCount] = {"eye", "mouth", "full", "mark"};
struct Timing { uint32_t frames, max_us; uint64_t total_us; };
Timing s_timing[kStatCount] = {};
int64_t s_timing_window_us = 0;
bool s_frame_force = false, s_frame_face = false;
int64_t s_frame_t0 = 0;

void note_time(Stat stat, int64_t us)
{
    Timing &t = s_timing[stat];
    ++t.frames;
    t.total_us += static_cast<uint64_t>(us);
    if (us > t.max_us) t.max_us = static_cast<uint32_t>(us);
}

// 画面の中心のまわりに s_view 度（時計回り）回した位置へ、スプライトを回して送る。(ux, uy) は回す前の画面での、スプライトの中心（連続の座標）。
// 角度 0 では pushSprite と同じ画素に写る（中心と軸を画素の中心に合わせる）。描かれるのはスプライトを回した四角の中だけ（外は触らない）。
void push_rotated(LGFX_Sprite &sprite, float ux, float uy)
{
    auto &d = M5.Display;
    const float cx = d.width() * 0.5f, cy = d.height() * 0.5f;
    const float c = std::cos(s_view * kDegToRad), s = std::sin(s_view * kDegToRad);
    const float dx = ux - cx, dy = uy - cy;
    const float px = cx + dx * c - dy * s, py = cy + dx * s + dy * c;
    sprite.setPivot(sprite.width() * 0.5f - 0.5f, sprite.height() * 0.5f - 0.5f);
    sprite.pushRotateZoom(&d, px - 0.5f, py - 0.5f, s_view, 1.0f, 1.0f);
}

// ---- マイクミュート ----
// 状態を持つだけ。効かせるのは起動語の待受（voice_listen.cpp の standby_step / standby_service が nk_sw_mic_muted を見る）。
constexpr char kNvsNamespace[] = "nk_sw";
constexpr char kNvsKeyMicMute[] = "micmute";
std::atomic<bool> s_mic_muted{false};

// ---- 操作の要求（main のループ・サンプラが取り出す）----
std::atomic<bool> s_talk_request{false}, s_surprise_request{false};
// シリアルの tap / swipe / bright（画面に触れずに試す）: [種類:8（1 = タップ、2 = スワイプ、3 = 明るさ）][a:16][b:16]。0 = 要求なし。
// 画面（明るさの命令も QSPI のバスを使う）に触るのは main タスクだけにするので、nk_sw_touch_step が取り出して行う。
std::atomic<uint64_t> s_touch_test{0};

// ---- 音量・明るさの調整（画面のタッチ）----
// 画面を 1 回タップすると調整の表示（ゲージ）が出て、その間だけ、上下のスワイプで音量、左右のスワイプで明るさが変わる
// （タップせずにスワイプしても変わらない。下げて持ち歩く間に、体や服が触れて変わらないように）。もう 1 回タップするか、kAdjustIdleMs 触らなければ閉じる。
// 上下・左右は、表示の向き（nk_sw_view_angle）で見た向き（下げて逆さまのときも、見えている上が「上」）。
// 1 回の押しでは、先に kAdjustLockPx 動いた方の向きだけを変える（斜めに動かしても、もう片方は変わらない）。
// 音量は 0〜kVolumeMax（聞きとりの「上」の上限と同じ）、明るさは kBrightnessMin〜255（0 にはしない: 画面が消えると、戻す操作が見えない）。
// 明るさは動かしている間すぐ変え、音量は指を離したときに効かせる。どちらも、離したときに NVS に保存する（音量は声の設定と同じ場所、明るさは nk_sw / bright）。
constexpr uint32_t kAdjustIdleMs = 4000;
constexpr float kAdjustLockPx = 12.0f;
constexpr float kAdjustFullPx = 300.0f;        // これだけ動かすと、端から端まで変わる
constexpr int kVolumeMax = 200;
constexpr int kBrightnessMin = 20;
constexpr char kNvsKeyBright[] = "bright";
enum class Axis : uint8_t { None, Volume, Brightness };
struct Adjust {
    bool active = false;        // 調整の表示が出ている
    bool pressed = false;       // 押している
    bool ignore = false;        // この押しは声を止めた（調整に入らず、変えない）
    Axis axis = Axis::None;     // この押しで変える向き
    Axis last = Axis::None;     // この表示の間に、最後に変えたもの（印）
    int start = 0;              // 押したときの値
    int volume = 0, brightness = 0;
    bool changed = false;       // この押しで値が変わった（離したときに保存する）
    uint32_t touched_ms = 0;    // 最後に触れた・入った時刻
} s_adj;

// ---- 印 ----
// 配置（画面の中心から、顔の向きの座標。顔と一緒に回る。466 px の円の半径は 233）:
//   顔: draw_face の 4 倍の顔の枠の中心から kFaceShiftY（20 px）下げて置く（枠の中心のままでは、目が多くて見た目の重心が上に寄る）。
//     目のスプライトは y -92〜+4・x ±144、口は y +4〜132・x ±64。目の中心は y -48、口の線は y +72。四隅でも半径 172。
//   マイクミュートの印: 56×56 のスプライトを、顔の真下の y = +176 に置く（y 148〜204。四隅で半径 206）。顔の口・オーブ（半径 144）と重ならない。
//   耳（聞いている印）: 半径 210〜220 の弧を、顔の右（0°）と左（180°）のまわり ±25° に。目のスプライト（x ±144）の外。
//   マイクミュートの縁: 半径 227〜232 の全周の輪（暗い赤）。回しても形が変わらないので、角度が変わったときの描き直しでは消さず、描き直さない。
// 回したスプライトは自分の四角を黒で上書きするので、印は顔・オーブのスプライトの外に置く（重なると、顔を描くたびに印が欠ける）。
// 全体の描き直し（nk_sw_frame_begin）は、全面ではなく、印の届く半径（耳を出していれば 222、なければ 208）までの円だけを消す。
// 全面を消すのは、起動画面の後の最初の 1 回だけ（そのときは縁も描き直す）。
constexpr float kFaceShiftY = 20.0f;           // 顔を下げる量（4 倍の顔の 5 目盛り）
constexpr int kClearRadiusEars = 222, kClearRadius = 208;
constexpr int kRimInner = 227, kRimOuter = 232;
constexpr float kRimDim = 0.28f, kRimBright = 0.60f;   // 縁の赤（255, 50, 35）の明るさ: ふだん / 切り替えた直後 1.5 秒
constexpr int kIconSize = 56;
constexpr float kIconOffsetY = 176.0f;
constexpr int kEarInner = 210, kEarOuter = 220;
constexpr float kEarHalfDeg = 25.0f;
constexpr uint32_t kEarPeriodMs = 1200;        // 耳の明るさの脈の周期（4 段。段が替わるときだけ描く）
constexpr uint32_t kToastMs = 1500;            // 切り替えた直後に、印を明るく出す時間（解いたときは緑のマイクの印を出して消す）

// 調整のゲージ（耳と同じ帯の弧。調整の表示が出ている間は、耳を出さない）:
//   音量: 顔の右の縦の弧（右下 +40° から右上 −40° まで。下から上へ伸びる）。明るさ: 顔の上の横の弧（左上 230° から右上 310° まで。左から右へ伸びる）。
//   値は 0〜kGaugeSpanDeg の度で持ち、変わった分の弧だけを塗り直す（全体を描くのは、出すとき・角度が変わったとき）。
constexpr int kGaugeSpanDeg = 80;
constexpr float kVolGaugeEnd = 40.0f;          // 音量の弧の下の端（ここから反時計回りに伸びる）
constexpr float kBrightGaugeStart = 230.0f;    // 明るさの弧の左の端（ここから時計回りに伸びる）
struct GaugeDrawn { bool shown; int volume, brightness; };
GaugeDrawn s_gauge = {false, 0, 0};

enum class Icon : uint8_t { None, MutedDim, MutedBright, MicOn, Volume, Brightness };
Icon s_icon_drawn = Icon::None;
uint8_t s_ear_drawn = 0;                       // 0 = 出していない、1〜4 = 明るさの段
enum class Rim : uint8_t { Off, Dim, Bright };
Rim s_rim_drawn = Rim::Off;
bool s_screen_cleared_once = false;            // 起動画面の後に、全面を消したか
bool s_rim_redraw = false;                     // 全面を消した直後（縁を描き直す）
bool s_last_muted = false;
uint32_t s_toast_until_ms = 0;
bool s_toast_active = false;
M5Canvas *s_icon = nullptr;
bool s_icon_failed = false;

uint16_t scale565(int r, int g, int b, float k)
{
    return lgfx::color565(static_cast<uint8_t>(r * k), static_cast<uint8_t>(g * k), static_cast<uint8_t>(b * k));
}

bool icon_ready()
{
    if (s_icon) return true;
    if (s_icon_failed) return false;
    auto *icon = new M5Canvas(&M5.Display);
    icon->setPsram(true);
    icon->setColorDepth(16);
    if (!icon->createSprite(kIconSize, kIconSize)) {
        delete icon;
        s_icon_failed = true;
        ESP_LOGW(kTag, "印のスプライト（%dx%d）を確保できなかった。マイクミュートの印は出さない", kIconSize, kIconSize);
        return false;
    }
    s_icon = icon;
    return true;
}

constexpr uint16_t kVolumeInk = lgfx::color565(90, 200, 230);       // 音量: 水色
constexpr uint16_t kBrightnessInk = lgfx::color565(245, 200, 80);   // 明るさ: 黄
constexpr uint16_t kGaugeTrack = lgfx::color565(56, 56, 56);        // ゲージの伸びていない部分

// マイク（丸い頭の胴・受け皿の弧・脚・台）。ミュートは赤で、左上から右下へ斜線（まわりを黒で抜く）。解いた直後は緑で、斜線なし。
// 調整の間は、最後に変えたものの印: 音量はスピーカー（四角い胴と右に開く台形）に音の波 2 本、明るさは太陽（丸と 8 本の光）。
// 16 ビットのスプライトなので、なめらかな線（drawWideLine）を使ってよい。fillArc の角度は 0° が右・時計回り（0〜180° が下半分）。
void paint_icon(M5Canvas &c, Icon icon)
{
    c.fillScreen(TFT_BLACK);
    if (icon == Icon::None) return;
    const int x = kIconSize / 2, y = kIconSize / 2;
    if (icon == Icon::Volume) {
        c.fillRect(x - 22, y - 8, 11, 16, kVolumeInk);
        c.fillTriangle(x - 12, y - 8, x, y - 20, x, y + 20, kVolumeInk);
        c.fillTriangle(x - 12, y - 8, x - 12, y + 8, x, y + 20, kVolumeInk);
        c.fillArc(x + 2, y, 11, 8, 315.0f, 45.0f, kVolumeInk);
        c.fillArc(x + 2, y, 20, 17, 310.0f, 50.0f, kVolumeInk);
        return;
    }
    if (icon == Icon::Brightness) {
        c.fillCircle(x, y, 9, kBrightnessInk);
        for (int i = 0; i < 8; ++i) {
            const float a = i * 45.0f * kDegToRad;
            const float ca = std::cos(a), sa = std::sin(a);
            c.drawWideLine(x + static_cast<int>(std::lround(14.0f * ca)), y + static_cast<int>(std::lround(14.0f * sa)),
                           x + static_cast<int>(std::lround(22.0f * ca)), y + static_cast<int>(std::lround(22.0f * sa)), 1.8f, kBrightnessInk);
        }
        return;
    }
    const uint16_t ink = icon == Icon::MicOn ? lgfx::color565(120, 230, 140)
                       : scale565(255, 80, 60, icon == Icon::MutedBright ? 1.0f : 0.45f);
    c.fillArc(x, y - 3, 15, 12, 0.0f, 180.0f, ink);       // 受け皿（y -3〜+12）
    c.fillRoundRect(x - 7, y - 23, 14, 28, 7, ink);       // 胴（y -23〜+5）
    c.fillRect(x - 1, y + 11, 3, 8, ink);                 // 脚
    c.fillRect(x - 9, y + 19, 19, 3, ink);                // 台
    if (icon != Icon::MicOn) {
        c.drawWideLine(x - 17, y - 19, x + 17, y + 19, 3.5f, TFT_BLACK);
        c.drawWideLine(x - 17, y - 19, x + 17, y + 19, 1.8f, ink);
    }
}

void draw_icon(Icon icon)
{
    if (!icon_ready()) return;
    paint_icon(*s_icon, icon);
    auto &d = M5.Display;
    d.startWrite();
    push_rotated(*s_icon, d.width() * 0.5f, d.height() * 0.5f + kIconOffsetY);
    d.endWrite();
}

// 耳: level 0 は消す（黒で同じ弧を塗る）。fillArc は画素を読み戻さない。左右を別々に送る（離れた 2 か所を 1 回にまとめると、間も送る）。
void draw_ears(uint8_t level)
{
    static constexpr float kLevel[5] = {0.0f, 0.40f, 0.60f, 0.80f, 1.0f};
    auto &d = M5.Display;
    const uint16_t ink = level == 0 ? TFT_BLACK : scale565(90, 220, 150, kLevel[level]);
    const int cx = d.width() / 2, cy = d.height() / 2;
    for (int side = 0; side < 2; ++side) {
        const float mid = s_view + side * 180.0f;   // fillArc の角度は 0° が右・時計回り。顔の右は、回した角度の向き
        d.startWrite();
        d.fillArc(cx, cy, kEarOuter, kEarInner, mid - kEarHalfDeg, mid + kEarHalfDeg, ink);
        d.endWrite();
    }
}

// マイクミュートの縁: Off は黒で同じ輪を塗って消す。全周なので 1 回の転送は全面（434 KB）になる。切り替えたときと全面を消したときだけ描く。
void draw_rim(Rim rim)
{
    auto &d = M5.Display;
    const uint16_t ink = rim == Rim::Off ? TFT_BLACK : scale565(255, 50, 35, rim == Rim::Bright ? kRimBright : kRimDim);
    d.startWrite();
    d.fillArc(d.width() / 2, d.height() / 2, kRimOuter, kRimInner, 0.0f, 360.0f, ink);
    d.endWrite();
}

// 値（0〜最大）を、ゲージの度（0〜kGaugeSpanDeg）にする。
int gauge_deg(int value, int low, int high)
{
    if (value <= low) return 0;
    if (value >= high) return kGaugeSpanDeg;
    return (value - low) * kGaugeSpanDeg / (high - low);
}

// 顔の向きの角度 a0〜a1（a0 < a1。0° が顔の右・時計回り）の弧を塗る。1 回の転送は、その弧を囲む四角だけ。
void gauge_arc(float a0, float a1, uint16_t color)
{
    if (a1 <= a0) return;
    auto &d = M5.Display;
    const float start = wrap360(s_view + a0);
    d.startWrite();
    d.fillArc(d.width() / 2, d.height() / 2, kEarOuter, kEarInner, start, start + (a1 - a0), color);
    d.endWrite();
}

// 音量の弧のうち、度 from〜to（下の端から数える）を塗る。明るさは、左の端から数える。
void volume_arc(int from, int to, uint16_t color) { gauge_arc(kVolGaugeEnd - to, kVolGaugeEnd - from, color); }
void brightness_arc(int from, int to, uint16_t color) { gauge_arc(kBrightGaugeStart + from, kBrightGaugeStart + to, color); }

// ゲージを今の状態に合わせる。full: 画面を消した直後（全部描く）。描いたら true。
bool draw_gauge(bool full)
{
    const bool shown = s_adj.active;
    const int volume = gauge_deg(s_adj.volume, 0, kVolumeMax), brightness = gauge_deg(s_adj.brightness, kBrightnessMin, 255);
    bool drew = false;
    if (shown && (full || !s_gauge.shown)) {
        volume_arc(0, volume, kVolumeInk);
        volume_arc(volume, kGaugeSpanDeg, kGaugeTrack);
        brightness_arc(0, brightness, kBrightnessInk);
        brightness_arc(brightness, kGaugeSpanDeg, kGaugeTrack);
        drew = true;
    } else if (shown) {
        // 変わった分だけ: 伸びた分は色で、縮んだ分は伸びていない色で
        if (volume > s_gauge.volume) volume_arc(s_gauge.volume, volume, kVolumeInk);
        else if (volume < s_gauge.volume) volume_arc(volume, s_gauge.volume, kGaugeTrack);
        if (brightness > s_gauge.brightness) brightness_arc(s_gauge.brightness, brightness, kBrightnessInk);
        else if (brightness < s_gauge.brightness) brightness_arc(brightness, s_gauge.brightness, kGaugeTrack);
        drew = volume != s_gauge.volume || brightness != s_gauge.brightness;
    } else if (s_gauge.shown && !full) {
        volume_arc(0, kGaugeSpanDeg, TFT_BLACK);
        brightness_arc(0, kGaugeSpanDeg, TFT_BLACK);
        drew = true;
    }
    s_gauge = {shown, volume, brightness};
    return drew;
}

uint8_t ear_level(uint32_t now_ms)
{
    const float phase = static_cast<float>(now_ms % kEarPeriodMs) / kEarPeriodMs;
    const float tri = 1.0f - std::fabs(2.0f * phase - 1.0f);   // 0 → 1 → 0
    const int level = 1 + static_cast<int>(tri * 4.0f);
    return static_cast<uint8_t>(level > 4 ? 4 : level);
}

// ---- 起動画面 ----
// 466 px の円: 縁に進み具合の輪（半径 214〜224。12 時から時計回り）、その内側（半径 200）に文字。文字は Font0（6×8）の倍。
//   声の名前 2 行（2 倍、中心 y -92 / -68。行ごとに、その高さの弦の幅まで）、booting（3 倍、y -24）、段の名前（2 倍、y +36）。
constexpr int kBootRingInner = 214, kBootRingOuter = 224, kBootTextRadius = 200;
bool s_boot_inited = false;
int s_boot_last_pct = -1;

// 円の中心から dy（上下の端のうち遠い方）の高さで、文字を置ける幅
int chord_width(int dy)
{
    const int r = kBootTextRadius;
    if (dy < 0) dy = -dy;
    if (dy >= r) return 0;
    return static_cast<int>(2.0f * std::sqrt(static_cast<float>(r * r - dy * dy))) - 8;
}

void boot_init()
{
    if (s_boot_inited) return;
    s_boot_inited = true;
    auto &d = M5.Display;
    d.setRotation((nk_board_base_rotation() + s_boot_quarter) % 4);
    d.fillScreen(TFT_BLACK);
    const int cx = d.width() / 2, cy = d.height() / 2;
    d.fillArc(cx, cy, kBootRingOuter, kBootRingInner, 0.0f, 360.0f, lgfx::color565(40, 40, 40));
    d.setTextDatum(middle_center);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.setTextSize(3);
    d.drawString("booting", cx, cy - 24);
    d.setTextSize(1);
}

}  // namespace

void nk_sw_init(void)
{
    // 最初の角度（起動画面の向き）: サンプラが動き出す前に、加速度を読んで決める（数回読んで、重力として使える値が取れたら決める）。
    // 取れない・平らに置いている（面内の成分が小さい）なら、手に持った向き（0°）。
    float angle = 0;
    if (M5.Imu.isEnabled()) {
        for (int i = 0; i < 5; ++i) {
            if (M5.Imu.update() & m5::IMU_Class::sensor_mask_accel) {
                float plane = 0, deg = 0;
                if (gravity_angle(M5.Imu.getRawData(0), M5.Imu.getRawData(1), M5.Imu.getRawData(2), &plane, &deg) && plane > kPlaneOn)
                    angle = std::round(deg);
                break;
            }
            m5gfx::delay(5);
        }
    }
    s_target = s_shown = s_view = wrap360(angle);
    s_boot_quarter = static_cast<uint8_t>(static_cast<int>(std::lround(s_target / 90.0f)) % 4);

    uint8_t mute = 0, bright = 0;
    bool bright_saved = false;
    nvs_handle_t handle;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) == ESP_OK) {
        if (nvs_get_u8(handle, kNvsKeyMicMute, &mute) != ESP_OK) mute = 0;   // キーが無い（初めての起動）は、起動語を待ち受ける
        bright_saved = nvs_get_u8(handle, kNvsKeyBright, &bright) == ESP_OK;
        nvs_close(handle);
    }
    s_mic_muted.store(mute != 0);
    s_last_muted = mute != 0;
    // 保存した明るさ（キーが無ければ、M5Unified が決めた明るさのまま）。下限より暗い値は、下限にする。
    if (bright_saved) M5.Display.setBrightness(bright < kBrightnessMin ? kBrightnessMin : bright);
    ESP_LOGI(kTag, "StopWatch UI: 角度=%d°（起動画面 %d°）マイクミュート=%s 明るさ=%u%s", static_cast<int>(s_target), s_boot_quarter * 90,
             mute ? "入" : "切", static_cast<unsigned>(M5.Display.getBrightness()), bright_saved ? "（保存した値）" : "");
}

void nk_sw_note_accel(int16_t ax, int16_t ay, int16_t az)
{
    const uint64_t seq = ((s_accel.load(std::memory_order_relaxed) >> 48) + 1) & 0xFFFF;   // 書くのはサンプラのタスクだけ
    s_accel.store((seq << 48) | (static_cast<uint64_t>(static_cast<uint16_t>(ax)) << 32)
                  | (static_cast<uint64_t>(static_cast<uint16_t>(ay)) << 16) | static_cast<uint16_t>(az),
                  std::memory_order_relaxed);
}

bool nk_sw_orientation_step(uint32_t now_ms, uint8_t quarter)
{
    const uint64_t packed = s_accel.load(std::memory_order_relaxed);
    const uint16_t seq = static_cast<uint16_t>(packed >> 48);
    if (seq == s_seen_seq) {
        // 新しいサンプルが無い（IMU を止めている・まだ始まっていない）: 目標を保つ。古い値で数え続けない。再開したら、フィルタも入れ直す。
        s_filter_ready = false;
        s_tracking = false;
        s_over = false;
    } else {
        s_seen_seq = seq;
        const float ax = static_cast<int16_t>(packed >> 32), ay = static_cast<int16_t>(packed >> 16), az = static_cast<int16_t>(packed);
        float plane = 0, raw = 0;
        if (gravity_angle(ax, ay, az, &plane, &raw)) {   // 振っている・落としているサンプルはフィルタに入れない
            if (!s_filter_ready) {
                s_fx = ax; s_fy = ay; s_fz = az;
                s_filter_ready = true;
            } else {
                s_fx += (ax - s_fx) * kFilter;
                s_fy += (ay - s_fy) * kFilter;
                s_fz += (az - s_fz) * kFilter;
            }
        }
        if (s_filter_ready && gravity_angle(s_fx, s_fy, s_fz, &plane, &raw)) {
            s_plane_ok = plane > (s_plane_ok ? kPlaneOff : kPlaneOn);
            if (!s_plane_ok) {
                s_tracking = false;   // 平らに置いた: 直前の角度のまま
                s_over = false;
            } else if (!s_tracking) {
                if (std::fabs(wrap180(raw - s_target)) <= kDeadbandDeg) {
                    s_over = false;
                } else if (!s_over) {
                    s_over = true;
                    s_over_since_ms = now_ms;
                } else if (now_ms - s_over_since_ms >= kTrackHoldMs) {
                    s_tracking = true;
                    s_settle_since_ms = now_ms;
                    s_last_raw = raw;
                }
            }
            if (s_plane_ok && s_tracking) {
                s_target = wrap360(std::round(raw));
                if (std::fabs(wrap180(raw - s_last_raw)) > kSettleDeg) s_settle_since_ms = now_ms;
                s_last_raw = raw;
                if (now_ms - s_settle_since_ms >= kSettleMs) {
                    s_tracking = false;
                    s_over = false;
                    ESP_LOGI(kTag, "[ROTATE] 角度 -> %d°（acc=%d,%d,%d 面内 %.2f）", static_cast<int>(s_target),
                             static_cast<int>(s_fx), static_cast<int>(s_fy), static_cast<int>(s_fz), static_cast<double>(plane));
                }
            }
        }
    }

    // 表示の角度を目標へ寄せる（近い向きへ回る）。
    const float diff = wrap180(s_target - s_shown);
    if (std::fabs(diff) <= kSnapDeg) {
        s_shown = s_target;
    } else {
        float step = diff * kFollow;
        if (step > kMaxStepDeg) step = kMaxStepDeg;
        if (step < -kMaxStepDeg) step = -kMaxStepDeg;
        if (std::fabs(step) < kSnapDeg) step = diff > 0 ? kSnapDeg : -kSnapDeg;
        s_shown = wrap360(s_shown + step);
    }
    s_view = wrap360(s_shown + 90.0f * (quarter & 3));
    if (s_view == s_view_reported) return false;
    s_view_reported = s_view;
    return true;
}

float nk_sw_view_angle(void) { return s_view; }

uint8_t nk_sw_boot_quarter(void) { return s_boot_quarter; }

void nk_sw_frame_begin(bool force, bool face)
{
    s_frame_force = force;
    s_frame_face = face;
    if (!force) return;
    s_frame_t0 = esp_timer_get_time();
    auto &d = M5.Display;
    d.startWrite();   // 消す・顔・印を、end の 1 回の転送にまとめる
    if (!s_screen_cleared_once) {
        // 起動画面の後の最初の 1 回: 全面を消す（起動画面の輪・文字は外の方まである）。縁は次の nk_sw_draw_overlay で描く。
        s_screen_cleared_once = true;
        d.fillScreen(TFT_BLACK);
        s_rim_drawn = Rim::Off;
        s_rim_redraw = true;
    } else {
        // 縁（半径 227〜）を残し、印の届く円だけを消す（顔・オーブ・マイクミュートの印は 206 まで、耳と調整のゲージは 220 まで）。
        d.fillCircle(d.width() / 2, d.height() / 2, s_ear_drawn || s_gauge.shown ? kClearRadiusEars : kClearRadius, TFT_BLACK);
    }
}

void nk_sw_frame_end(void)
{
    const int64_t now = esp_timer_get_time();
    if (s_frame_force) {
        M5.Display.endWrite();
        if (s_frame_face) note_time(kStatFull, esp_timer_get_time() - s_frame_t0);
        s_frame_force = false;
    }
    if (s_timing_window_us == 0) s_timing_window_us = now;
    if (now - s_timing_window_us < 10000000) return;
    for (int i = 0; i < kStatCount; ++i) {
        Timing &t = s_timing[i];
        if (t.frames == 0) continue;
        ESP_LOGI(kTag, "[FACE] %s frames=%lu avg=%.1fus max=%luus", kStatName[i], (unsigned long)t.frames,
                 static_cast<double>(t.total_us) / t.frames, (unsigned long)t.max_us);
        t = {};
    }
    s_timing_window_us = now;
}

void nk_sw_push_face_part(m5gfx::M5Canvas *canvas, int x, int y, bool eyes, bool force, int64_t t0)
{
    auto &d = M5.Display;
    d.startWrite();
    push_rotated(*canvas, x + canvas->width() * 0.5f, y + canvas->height() * 0.5f + kFaceShiftY);
    d.endWrite();   // force でなければ、ここでこの部分だけを送る（force なら nk_sw_frame_end でまとめて）
    if (!force) note_time(eyes ? kStatEye : kStatMouth, esp_timer_get_time() - t0);
}

void nk_sw_draw_overlay(uint32_t now_ms, bool force, bool face, bool listening, bool speaking)
{
    const int64_t t0 = esp_timer_get_time();
    bool drew = false;
    const bool muted = s_mic_muted.load();
    if (muted != s_last_muted) {
        s_last_muted = muted;
        s_toast_active = true;                   // 切り替えた直後は明るく出す（解いたときは、緑のマイクの印を出して消す）
        s_toast_until_ms = now_ms + kToastMs;
    }
    if (s_toast_active && static_cast<int32_t>(now_ms - s_toast_until_ms) >= 0) s_toast_active = false;
    // マイクミュートの間は、ふだんは暗く（焼き付きと電力）、切り替えた直後は明るく。
    // 調整の表示が出ていて、何かを変えた後は、変えたもの（音量・明るさ）の印を先に出す。
    const Icon icon = s_adj.active && s_adj.last == Axis::Volume ? Icon::Volume
                    : s_adj.active && s_adj.last == Axis::Brightness ? Icon::Brightness
                    : muted ? (s_toast_active ? Icon::MutedBright : Icon::MutedDim)
                            : (s_toast_active ? Icon::MicOn : Icon::None);
    if (force || icon != s_icon_drawn) {
        // 画面を消した直後で、出す印も無ければ、何も描かない（消した範囲のまま）。
        if (!(force && icon == Icon::None)) { draw_icon(icon); drew = true; }
        s_icon_drawn = icon;
    }
    // 耳と調整のゲージは同じ帯なので、調整の表示が出ている間は耳を出さない。消す方を先に描く（後から消すと、出した方が欠ける）。
    const uint8_t ear = face && listening && !speaking && !s_adj.active ? ear_level(now_ms) : 0;
    if (!force && ear == 0 && s_ear_drawn != 0) { draw_ears(0); drew = true; s_ear_drawn = 0; }
    if (draw_gauge(force)) drew = true;
    if (force || ear != s_ear_drawn) {
        if (ear != 0) { draw_ears(ear); drew = true; }
        s_ear_drawn = ear;
    }
    // マイクミュートの縁: 角度が変わっただけ（force）では描かない（消していないので残っている）。
    const Rim rim = muted ? (s_toast_active ? Rim::Bright : Rim::Dim) : Rim::Off;
    if (s_rim_redraw || rim != s_rim_drawn) {
        if (!(s_rim_redraw && rim == Rim::Off)) { draw_rim(rim); drew = true; }
        s_rim_drawn = rim;
        s_rim_redraw = false;
    }
    if (drew && !force) note_time(kStatMark, esp_timer_get_time() - t0);
}

void nk_sw_boot_progress(const char *label, int pct)
{
    boot_init();
    auto &d = M5.Display;
    const int cx = d.width() / 2, cy = d.height() / 2;
    // 進んだ分だけ塗る（巻き戻しは無い）。fillArc の角度は 0° が右・時計回りなので、12 時は 270°。
    const int from = s_boot_last_pct < 0 ? 0 : s_boot_last_pct;
    if (pct > from) {
        d.fillArc(cx, cy, kBootRingOuter, kBootRingInner, 270.0f + 3.6f * from, 270.0f + 3.6f * pct, lgfx::color565(60, 220, 120));
    }
    if (pct > s_boot_last_pct) s_boot_last_pct = pct;
    const int y = cy + 36;
    const int w = chord_width(44);
    d.fillRect(cx - w / 2, y - 8, w, 16, TFT_BLACK);
    d.setTextDatum(middle_center);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.setTextSize(2);
    d.drawString(label, cx, y);
    d.setTextSize(1);
}

void nk_sw_boot_voice_name(const char *text)
{
    boot_init();
    auto &d = M5.Display;
    const int cx = d.width() / 2, cy = d.height() / 2;
    // 2 行（中心 y -92 / -68、高さ 16）。行ごとに、その行の上端の高さの弦の幅まで詰め、入りきらなければ 2 行目の終わりを「~」にする（main.cpp の旧い描き方と同じ）。
    const int line_y[2] = {cy - 92, cy - 68};
    const int max_w[2] = {chord_width(100), chord_width(76)};
    d.setTextSize(2);
    d.setTextDatum(middle_center);
    static char lines[2][128];   // main タスクのスタックを使わない
    std::memset(lines, 0, sizeof lines);
    const char *next = text;
    for (int li = 0; li < 2; ++li) {
        char *line = lines[li];
        size_t n = 0;
        while (*next) {
            size_t bytes = 1;
            while (next[bytes] && (static_cast<unsigned char>(next[bytes]) & 0xc0) == 0x80) ++bytes;
            if (n + bytes >= sizeof lines[li] - 1) break;
            std::memcpy(line + n, next, bytes);
            line[n + bytes] = 0;
            if (d.textWidth(line) > max_w[li]) {
                line[n] = 0;
                break;
            }
            n += bytes;
            next += bytes;
        }
    }
    if (*next) {
        char *line = lines[1];
        size_t n = std::strlen(line);
        for (;;) {
            line[n] = '~';
            line[n + 1] = 0;
            if (d.textWidth(line) <= max_w[1] || n == 0) break;
            do { --n; } while (n && (static_cast<unsigned char>(line[n]) & 0xc0) == 0x80);
        }
    }
    d.fillRect(cx - max_w[1] / 2, line_y[0] - 8, max_w[1], line_y[1] - line_y[0] + 16, TFT_BLACK);
    d.setTextColor(TFT_WHITE, TFT_BLACK);
    d.drawString(lines[0], cx, line_y[0]);
    d.drawString(lines[1], cx, line_y[1]);
    d.setTextSize(1);
}

bool nk_sw_mic_muted(void) { return s_mic_muted.load(); }

void nk_sw_set_mic_mute(bool muted, bool save)
{
    s_mic_muted.store(muted);
    bool saved = false;
    if (save) {
        nvs_handle_t handle;
        if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) == ESP_OK) {
            saved = nvs_set_u8(handle, kNvsKeyMicMute, muted ? 1 : 0) == ESP_OK && nvs_commit(handle) == ESP_OK;
            nvs_close(handle);
        }
        if (!saved) ESP_LOGW(kTag, "[MICMUTE] NVS に保存できなかった（次の起動では前の状態に戻る）");
    }
    ESP_LOGI(kTag, "[MICMUTE] %s%s", muted ? "入（起動語を待ち受けない）" : "切（起動語を待ち受ける）", save ? (saved ? "・保存した" : "") : "・保存しない");
}

bool nk_sw_toggle_mic_mute(void)
{
    const bool muted = !s_mic_muted.load();
    nk_sw_set_mic_mute(muted, true);
    return muted;
}

// ---- 音量・明るさの調整（画面のタッチ）----
namespace {

bool save_u8(const char *key, uint8_t value)
{
    nvs_handle_t handle;
    if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) != ESP_OK) return false;
    const bool ok = nvs_set_u8(handle, key, value) == ESP_OK && nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

int clamp_int(int v, int low, int high) { return v < low ? low : v > high ? high : v; }

// 今の音量・明るさを読む（声の「上」「下」や設定の画面でも変わるので、押すたび・入るたびに読み直す）。
void adjust_load()
{
    s_adj.volume = clamp_int(nk_voice_config_get_volume(), 0, kVolumeMax);
    s_adj.brightness = clamp_int(M5.Display.getBrightness(), kBrightnessMin, 255);
}

// 押した。話している・歌っている声があれば止めて、その押しでは何もしない（今までの「タップで声を止める」）。
void stroke_begin(uint32_t now_ms)
{
    s_adj.pressed = true;
    s_adj.axis = Axis::None;
    s_adj.changed = false;
    s_adj.ignore = voice_player_speech_stop();
    if (s_adj.ignore) ESP_LOGI(kTag, "[TOUCH] タップ -> 声を止める");
    if (s_adj.active) {
        adjust_load();
        s_adj.touched_ms = now_ms;
    }
}

// 押してからの移動（画面の座標。x 右・y 下）。調整の表示が出ている間だけ、表示の向きで見た上下・左右に分けて、値を変える。
void stroke_move(int dx, int dy, uint32_t now_ms)
{
    if (!s_adj.active || s_adj.ignore) return;
    s_adj.touched_ms = now_ms;
    const float c = std::cos(s_view * kDegToRad), s = std::sin(s_view * kDegToRad);
    const float vx = dx * c + dy * s, vy = -dx * s + dy * c;   // 画面の座標 → 表示の向きの座標（push_rotated の逆）
    if (s_adj.axis == Axis::None) {
        if (std::fabs(vx) < kAdjustLockPx && std::fabs(vy) < kAdjustLockPx) return;
        s_adj.axis = std::fabs(vy) >= std::fabs(vx) ? Axis::Volume : Axis::Brightness;
        s_adj.start = s_adj.axis == Axis::Volume ? s_adj.volume : s_adj.brightness;
    }
    if (s_adj.axis == Axis::Volume) {
        const int value = clamp_int(s_adj.start + static_cast<int>(std::lround(-vy * kVolumeMax / kAdjustFullPx)), 0, kVolumeMax);
        if (value == s_adj.volume) return;
        s_adj.volume = value;   // 効かせるのは離したとき（stroke_end）
    } else {
        const int value = clamp_int(s_adj.start + static_cast<int>(std::lround(vx * (255 - kBrightnessMin) / kAdjustFullPx)), kBrightnessMin, 255);
        if (value == s_adj.brightness) return;
        s_adj.brightness = value;
        M5.Display.setBrightness(static_cast<uint8_t>(value));
    }
    s_adj.changed = true;
    s_adj.last = s_adj.axis;
}

// 離した。click: 動かさずに離した（タップ）。
void stroke_end(bool click, uint32_t now_ms)
{
    if (!s_adj.pressed) return;
    s_adj.pressed = false;
    if (s_adj.ignore) return;
    if (click) {
        s_adj.active = !s_adj.active;
        s_adj.last = Axis::None;
        s_adj.touched_ms = now_ms;
        if (s_adj.active) adjust_load();
        ESP_LOGI(kTag, "[ADJUST] %s（音量 %d・明るさ %d）", s_adj.active ? "入" : "切", s_adj.volume, s_adj.brightness);
        return;
    }
    if (!s_adj.active || !s_adj.changed) return;
    s_adj.touched_ms = now_ms;
    if (s_adj.axis == Axis::Volume) {
        // 声で音量を変えたとき（voice_listen.cpp）と同じ順: 効かせる・設定に入れる・保存する・画面へ知らせる
        const uint8_t volume = static_cast<uint8_t>(s_adj.volume);
        voice_player_set_volume(volume);
        nk_voice_config_set_volume(volume);
        const esp_err_t err = nk_voice_config_save_volume();
        nk_ble_notify_voice_volume(volume);
        ESP_LOGI(kTag, "[ADJUST] 音量 %d -> %d%s", s_adj.start, s_adj.volume, err == ESP_OK ? "（保存した）" : "（保存できなかった）");
    } else {
        const bool saved = save_u8(kNvsKeyBright, static_cast<uint8_t>(s_adj.brightness));
        ESP_LOGI(kTag, "[ADJUST] 明るさ %d -> %d%s", s_adj.start, s_adj.brightness, saved ? "（保存した）" : "（保存できなかった）");
    }
}

// 明るさを変える（下限より暗くはしない）。シリアルの bright から。
void set_brightness(int value, bool save)
{
    const uint8_t brightness = static_cast<uint8_t>(clamp_int(value, kBrightnessMin, 255));
    M5.Display.setBrightness(brightness);
    const bool saved = save && save_u8(kNvsKeyBright, brightness);
    ESP_LOGI(kTag, "[BRIGHT] 明るさ=%u（下限 %d）%s", static_cast<unsigned>(brightness), kBrightnessMin,
             save ? (saved ? "・保存した" : "・保存できなかった") : "・保存しない");
}

void request_touch_test(int kind, int a, int b)
{
    s_touch_test.store((static_cast<uint64_t>(kind) << 32) | (static_cast<uint64_t>(static_cast<uint16_t>(a)) << 16) | static_cast<uint16_t>(b));
}

}  // namespace

void nk_sw_touch_step(uint32_t now_ms)
{
    // シリアルの tap / swipe: 本物のタッチと同じ道（押す → 動かす → 離す）を通す。bright は明るさを直に変える。
    if (const uint64_t test = s_touch_test.exchange(0)) {
        const int kind = static_cast<int>(test >> 32), a = static_cast<int16_t>(test >> 16), b = static_cast<int16_t>(test);
        if (kind == 3) {
            set_brightness(a, b != 0);
        } else {
            stroke_begin(now_ms);
            if (kind == 2) stroke_move(a, b, now_ms);
            stroke_end(kind == 1, now_ms);
        }
    }
    if (M5.Touch.isEnabled()) {
        const auto &t = M5.Touch.getDetail(0);
        if (t.wasPressed()) stroke_begin(now_ms);
        // 座標は、動き始めてから（M5Unified の flick / drag）だけ進む。押した位置からの移動で決める（足し込まないので、読み飛ばしてもずれない）
        if (s_adj.pressed && t.isPressed() && (t.isFlicking() || t.isDragging())) stroke_move(t.distanceX(), t.distanceY(), now_ms);
        if (t.wasReleased()) stroke_end(t.wasClicked(), now_ms);
    }
    if (s_adj.active && !s_adj.pressed && now_ms - s_adj.touched_ms >= kAdjustIdleMs) {
        s_adj.active = false;
        s_adj.last = Axis::None;
        ESP_LOGI(kTag, "[ADJUST] 切（%u 秒触らなかった）", static_cast<unsigned>(kAdjustIdleMs / 1000));
    }
}

void nk_sw_request_tap(void) { request_touch_test(1, 0, 0); }
void nk_sw_request_swipe(int dx, int dy) { request_touch_test(2, dx, dy); }
void nk_sw_request_brightness(int value, bool save) { request_touch_test(3, value, save ? 1 : 0); }
uint8_t nk_sw_brightness(void) { return M5.Display.getBrightness(); }

void nk_sw_request_talk(void) { s_talk_request.store(true); }
bool nk_sw_take_talk_request(void) { return s_talk_request.exchange(false); }
void nk_sw_request_surprise(void) { s_surprise_request.store(true); }
bool nk_sw_take_surprise_request(void) { return s_surprise_request.exchange(false); }

#endif  // CONFIG_NK_BOARD_STOPWATCH
