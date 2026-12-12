// StopWatch のビルドだけ（main/CMakeLists.txt が NK_BOARD_STOPWATCH のときだけ SRCS に入れる）。説明は stopwatch_ui.h。
#include "stopwatch_ui.h"

#if CONFIG_NK_BOARD_STOPWATCH

#include <atomic>
#include <cmath>

#include <M5Unified.hpp>

#include "esp_log.h"
#include "nvs.h"

namespace {

constexpr char kTag[] = "nk-sw";

// ---- 上下の向き ----
// BMI270 の向き（実機の測定。M5Unified は StopWatch の軸を付け替えない）:
//   画面を上にして平らに置く → az = +1 g。ストラップで下げて（KEY A / KEY B が下）立てる → ax = +1 g。手に持って（ボタンが上）立てる → ax = -1 g。
// つまり ax / |a| が「画面の縦の向きに重力がどれだけ乗っているか」で、正なら下げた向き（180° 回す）、負なら手に持った向き。
constexpr float kLsbPerG = 4096.0f;          // ±8 g
constexpr float kFlipThreshold = 0.40f;      // |ax| / |a| がこれを超えた側へ切り替える（水平から約 24°）。間は直前の向きのまま
constexpr float kMinG = 0.7f, kMaxG = 1.3f;  // |a| がこの外（振っている・落としている）の間は、重力の向きとして使わない
constexpr uint32_t kFlipHoldMs = 500;        // 反対側のしきい値を、これだけ続けて超えたら切り替える
constexpr float kFilter = 0.25f;             // 50 ms 周期の 1 次の低域通過（時定数 約 0.17 秒）

// サンプラ → main の受け渡し: [seq:16][ax:16][ay:16][az:16] を 1 つの 64 bit に詰める（3 軸が揃う）。
std::atomic<uint64_t> s_accel{0};
std::atomic<bool> s_flipped{false};
uint16_t s_seen_seq = 0;
bool s_filter_ready = false;
float s_fx = 0, s_fy = 0, s_fz = 0;
uint32_t s_candidate_since_ms = 0;
bool s_candidate_active = false;

// しきい値を超えていれば、その側（true = 180° 回す）を *want に入れて true。間（平ら・横向き）と、重力として使えない大きさのときは false。
bool wanted_side(float ax, float ay, float az, bool *want)
{
    const float norm = std::sqrt(ax * ax + ay * ay + az * az) / kLsbPerG;
    if (norm < kMinG || norm > kMaxG) return false;
    const float u = ax / (norm * kLsbPerG);
    if (u > kFlipThreshold) { *want = true; return true; }
    if (u < -kFlipThreshold) { *want = false; return true; }
    return false;
}

// ---- ミュート ----
constexpr char kNvsNamespace[] = "nk_sw";
constexpr char kNvsKeyMute[] = "mute";
std::atomic<bool> s_muted{false};

void apply_mute(bool muted)
{
    // チャンネルの音量（声は 1、合図音は 0）を 0 / 255 にする。M5.Speaker の全体の音量（voice_player の鎖が持つ）には触らない。
    // チャンネルの音量は Speaker.begin / end をまたいで残り、再生タスクが次の PCM の塊（声は 512 標本）から読む。
    M5.Speaker.setAllChannelVolume(muted ? 0 : 255);
}

// ---- 印 ----
// 今の向きの画面の下端、中央。顔（中央の 288×224）・オーブ（中央の 256×256）の外。
constexpr int kIconBox = 48;
constexpr int kIconBottomMargin = 22;   // 円形なので、下端から少し離す（下端から 22 px で、弦の幅は 約 197 px）
constexpr uint32_t kToastMs = 1500;
enum class Icon : uint8_t { None, Muted, Sound };
Icon s_drawn = Icon::None;
bool s_last_muted = false;
bool s_toast_active = false;
uint32_t s_toast_until_ms = 0;

void draw_icon(Icon icon)
{
    auto &d = M5.Display;
    const int cx = d.width() / 2;
    const int cy = d.height() - kIconBottomMargin - kIconBox / 2;
    d.startWrite();
    d.fillRect(cx - kIconBox / 2, cy - kIconBox / 2, kIconBox, kIconBox, TFT_BLACK);
    if (icon != Icon::None) {
        const uint16_t ink = icon == Icon::Muted ? d.color565(255, 80, 60) : d.color565(120, 230, 140);
        // スピーカー: 四角い胴と、右に開く台形
        d.fillRect(cx - 20, cy - 7, 9, 14, ink);
        d.fillTriangle(cx - 12, cy - 7, cx - 1, cy - 17, cx - 1, cy + 17, ink);
        d.fillTriangle(cx - 12, cy - 7, cx - 12, cy + 7, cx - 1, cy + 17, ink);
        if (icon == Icon::Muted) {
            // ×（太さ 3）
            for (int o = -1; o <= 1; ++o) {
                d.drawLine(cx + 6 + o, cy - 9, cx + 22 + o, cy + 9, ink);
                d.drawLine(cx + 6 + o, cy + 9, cx + 22 + o, cy - 9, ink);
            }
        } else {
            // 音の波（右向きの弧 2 本）
            d.fillArc(cx + 1, cy, 9, 7, 315.0f, 45.0f, ink);
            d.fillArc(cx + 1, cy, 18, 16, 315.0f, 45.0f, ink);
        }
    }
    d.endWrite();
}

}  // namespace

void nk_sw_init(void)
{
    // 起動画面の向き: サンプラが動き出す前に、加速度を 1 回読んで決める（数回読んで、重力として使える値が取れたら決める。取れなければ手に持った向き）。
    bool flipped = false;
    if (M5.Imu.isEnabled()) {
        for (int i = 0; i < 5; ++i) {
            if (M5.Imu.update() & m5::IMU_Class::sensor_mask_accel) {
                bool want = false;
                if (wanted_side(M5.Imu.getRawData(0), M5.Imu.getRawData(1), M5.Imu.getRawData(2), &want)) flipped = want;
                break;
            }
            m5gfx::delay(5);
        }
    }
    s_flipped.store(flipped);

    uint8_t mute = 0;
    nvs_handle_t handle;
    if (nvs_open(kNvsNamespace, NVS_READONLY, &handle) == ESP_OK) {
        if (nvs_get_u8(handle, kNvsKeyMute, &mute) != ESP_OK) mute = 0;   // キーが無い（初めての起動）は、音を出す
        nvs_close(handle);
    }
    s_muted.store(mute != 0);
    s_last_muted = mute != 0;
    apply_mute(mute != 0);
    ESP_LOGI(kTag, "StopWatch UI: 向き=%s ミュート=%s", flipped ? "下げた向き（180°）" : "手に持った向き（0°）", mute ? "入" : "切");
}

void nk_sw_note_accel(int16_t ax, int16_t ay, int16_t az)
{
    const uint64_t seq = ((s_accel.load(std::memory_order_relaxed) >> 48) + 1) & 0xFFFF;   // 書くのはサンプラのタスクだけ
    s_accel.store((seq << 48) | (static_cast<uint64_t>(static_cast<uint16_t>(ax)) << 32)
                  | (static_cast<uint64_t>(static_cast<uint16_t>(ay)) << 16) | static_cast<uint16_t>(az),
                  std::memory_order_relaxed);
}

bool nk_sw_orientation_step(uint32_t now_ms)
{
    const uint64_t packed = s_accel.load(std::memory_order_relaxed);
    const uint16_t seq = static_cast<uint16_t>(packed >> 48);
    if (seq == s_seen_seq) {
        // 新しいサンプルが無い（IMU を止めている・まだ始まっていない）: 古い値で数え続けない。再開したら、フィルタも入れ直す。
        s_candidate_active = false;
        s_filter_ready = false;
        return false;
    }
    s_seen_seq = seq;
    const float ax = static_cast<int16_t>(packed >> 32), ay = static_cast<int16_t>(packed >> 16), az = static_cast<int16_t>(packed);
    if (!s_filter_ready) {
        s_fx = ax; s_fy = ay; s_fz = az;
        s_filter_ready = true;
    } else {
        s_fx += (ax - s_fx) * kFilter;
        s_fy += (ay - s_fy) * kFilter;
        s_fz += (az - s_fz) * kFilter;
    }
    bool want = false;
    const bool flipped = s_flipped.load();
    if (!wanted_side(s_fx, s_fy, s_fz, &want) || want == flipped) {
        s_candidate_active = false;
        return false;
    }
    if (!s_candidate_active) {
        s_candidate_active = true;
        s_candidate_since_ms = now_ms;
        return false;
    }
    if (now_ms - s_candidate_since_ms < kFlipHoldMs) return false;
    s_candidate_active = false;
    s_flipped.store(want);
    ESP_LOGI(kTag, "[ROTATE] 画面の向き -> %s（acc=%d,%d,%d）", want ? "下げた向き（180°）" : "手に持った向き（0°）",
             static_cast<int>(s_fx), static_cast<int>(s_fy), static_cast<int>(s_fz));
    return true;
}

bool nk_sw_flipped(void) { return s_flipped.load(); }

bool nk_sw_muted(void) { return s_muted.load(); }

void nk_sw_set_mute(bool muted, bool save)
{
    s_muted.store(muted);
    apply_mute(muted);
    bool saved = false;
    if (save) {
        nvs_handle_t handle;
        if (nvs_open(kNvsNamespace, NVS_READWRITE, &handle) == ESP_OK) {
            saved = nvs_set_u8(handle, kNvsKeyMute, muted ? 1 : 0) == ESP_OK && nvs_commit(handle) == ESP_OK;
            nvs_close(handle);
        }
        if (!saved) ESP_LOGW(kTag, "[MUTE] NVS に保存できなかった（次の起動では前の状態に戻る）");
    }
    ESP_LOGI(kTag, "[MUTE] %s%s", muted ? "入（音を出さない）" : "切（音を出す）", save ? (saved ? "・保存した" : "") : "・保存しない");
}

bool nk_sw_toggle_mute(void)
{
    const bool muted = !s_muted.load();
    nk_sw_set_mute(muted, true);
    return muted;
}

void nk_sw_draw_overlay(uint32_t now_ms, bool force)
{
    const bool muted = s_muted.load();
    if (muted != s_last_muted) {
        s_last_muted = muted;
        s_toast_active = !muted;                 // 解いた直後だけ、音が出る印を少し出す
        s_toast_until_ms = now_ms + kToastMs;
    }
    if (s_toast_active && static_cast<int32_t>(now_ms - s_toast_until_ms) >= 0) s_toast_active = false;
    const Icon want = muted ? Icon::Muted : (s_toast_active ? Icon::Sound : Icon::None);
    if (!force && want == s_drawn) return;
    // 画面を消した直後で、出す印も無ければ、何も描かない（消した範囲のまま）。
    if (force && want == Icon::None) { s_drawn = Icon::None; return; }
    draw_icon(want);
    s_drawn = want;
}

#endif  // CONFIG_NK_BOARD_STOPWATCH
