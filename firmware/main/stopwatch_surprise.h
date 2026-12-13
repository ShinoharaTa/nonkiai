#pragma once

// StopWatch のビルド（Kconfig の NK_BOARD_STOPWATCH）だけが使う: 強い G と転がりの検出と、そのときに話す驚きの声。
// StopWatch は首や鞄から下げて持ち歩くので、たたく・うなずく・揺らすなどの動きの認識（motion_detector）はしない。
// 代わりに、強く振られた・ぶつけた・転がったときだけ「うわぁ〜」と驚く（サンプラ imu_sampler.cpp が 1 サンプルずつ渡す）。
// ESP-IDF に依らない（ホストでも試せる）。数値はこのファイルの先頭の 1 か所。
//
// 強い G: 加速度の大きさが kShockG（2.5 g）以上の時間が kShockHoldS（10 ms）続いたとき。または kImpactG（5 g）以上が kImpactHoldS（5 ms）続いたとき。
//   腕で強く振る（振幅 10 cm・3 往復/秒で約 3.6 g）・落として受け止める・ぶつける、が当たる。1〜2 サンプルの鋭い山（指でたたく・机に置く）は、5 g に届かなければ当たらない。
// 転がり: 角速度（ベクトル）を、時定数 kTurnTauS（1.5 秒）で漏らしながら足した回転の量が kTurnDeg（240°）以上になったとき。
//   向きを符号つきで足すので、下げて歩くときの振り子の揺れ（行って戻る）はたまらない。手に持つ・下げるの持ち替え（180°）でも届かない。
//   同じ向きに 1 回転を約 1.3 秒より速く回すと届く（ゆっくり回す分は漏れて届かない: 150°/秒なら 225° で頭打ち）。

#include <math.h>
#include <stdint.h>

namespace nk {

enum class Surprise : uint8_t { None, Shock, Tumble };

class SurpriseDetector {
public:
    static constexpr float kAccelLsbPerG = 4096.0f;      // ±8 g
    static constexpr float kGyroLsbPerDps = 16.384f;     // ±2000 dps
    static constexpr float kShockG = 2.5f;
    static constexpr float kShockHoldS = 0.010f;
    static constexpr float kImpactG = 5.0f;
    static constexpr float kImpactHoldS = 0.005f;
    static constexpr float kTurnDeg = 240.0f;
    static constexpr float kTurnTauS = 1.5f;

    // 生値を 1 サンプル渡す。dt_s はサンプルの周期。当たったら種類を返し、たまった量を捨てる（続けて当たらないよう、呼び手が間を空ける）。
    Surprise update(int16_t ax, int16_t ay, int16_t az, int16_t gx, int16_t gy, int16_t gz, float dt_s)
    {
        const float fx = ax, fy = ay, fz = az;
        const float g = sqrtf(fx * fx + fy * fy + fz * fz) / kAccelLsbPerG;
        if (g > peak_g_) peak_g_ = g;
        shock_s_ = g >= kShockG ? shock_s_ + dt_s : 0.0f;
        impact_s_ = g >= kImpactG ? impact_s_ + dt_s : 0.0f;

        const float keep = 1.0f - dt_s / kTurnTauS;
        const float k = dt_s / kGyroLsbPerDps;
        turn_[0] = turn_[0] * keep + gx * k;
        turn_[1] = turn_[1] * keep + gy * k;
        turn_[2] = turn_[2] * keep + gz * k;
        const float turn = sqrtf(turn_[0] * turn_[0] + turn_[1] * turn_[1] + turn_[2] * turn_[2]);
        if (turn > peak_turn_) peak_turn_ = turn;

        // 半サンプルぶんの余裕を引く（周期の丸めで、ちょうどの長さを 1 サンプル取りこぼさない）
        Surprise hit = Surprise::None;
        if (shock_s_ >= kShockHoldS - 0.5f * dt_s || impact_s_ >= kImpactHoldS - 0.5f * dt_s) hit = Surprise::Shock;
        else if (turn >= kTurnDeg) hit = Surprise::Tumble;
        if (hit != Surprise::None) {
            hit_g_ = peak_g_;
            hit_turn_ = turn;
            clear();
        }
        return hit;
    }

    // 読み出しが途切れた後（発話・聞きとり・起動語の判定の間）に呼ぶ。途切れる前の量を持ち越さない。
    void reset() { clear(); peak_g_ = peak_turn_ = 0.0f; }

    // 当たったときの値（ログ用）
    float hit_g() const { return hit_g_; }
    float hit_turn_deg() const { return hit_turn_; }
    // 前に take_peaks を呼んでからの最大（基準に届かなかった動きの大きさを、ログで見るため）
    void take_peaks(float *g, float *turn_deg)
    {
        *g = peak_g_;
        *turn_deg = peak_turn_;
        peak_g_ = peak_turn_ = 0.0f;
    }

private:
    void clear()
    {
        shock_s_ = impact_s_ = 0.0f;
        turn_[0] = turn_[1] = turn_[2] = 0.0f;
    }

    float shock_s_ = 0.0f, impact_s_ = 0.0f;
    float turn_[3] = {0.0f, 0.0f, 0.0f};
    float peak_g_ = 0.0f, peak_turn_ = 0.0f;
    float hit_g_ = 0.0f, hit_turn_ = 0.0f;
};

// 驚きの声（5 種）。英語の声の端末（nk_tts_lang_en）は英語で話す。
// 日本語の文の「〜」は、前が「ぁ」「あ」のときだけ伸ばして読まれる（「きゃ〜」は伸びず、「きゃあ〜」は伸びる。実機の say -v で確かめた）。
constexpr int kSurpriseTextCount = 5;
inline const char *surprise_text(int index, bool english)
{
    static const char *const kJa[kSurpriseTextCount] = {
        "うわぁ〜！",
        "わわわっ、びっくりしたぁ〜！",
        "ひゃあ〜、目が回る〜！",
        "おっとっと、あぶないよ〜！",
        "きゃあ〜、やさしくしてね！",
    };
    static const char *const kEn[kSurpriseTextCount] = {
        "Whoa!",
        "Wah, you scared me!",
        "Eek, I'm getting dizzy!",
        "Oops, careful!",
        "Yikes, be gentle with me!",
    };
    if (index < 0 || index >= kSurpriseTextCount) index = 0;
    return english ? kEn[index] : kJa[index];
}

// 直前（previous。無ければ -1）と違う 1 つを選ぶ。
inline int surprise_choose(uint32_t random, int previous)
{
    if (previous < 0 || previous >= kSurpriseTextCount) return static_cast<int>(random % kSurpriseTextCount);
    return (previous + 1 + static_cast<int>(random % (kSurpriseTextCount - 1))) % kSurpriseTextCount;
}

}  // namespace nk
