#include "nk_event_core.h"
// DLS-019: ギャップレス連続ストリーミング再生 (notif DLS-096 準拠)
// DLS-020: 日本語TTS（HTS / OpenJTalk）移植とM5.Speaker連携
//
// 動作方針:
//   1. voice_hts_synthesize_text() でテキストから 16kHz PCM (PSRAM) を合成
//   2. 合成された PCM を 512 サンプルずつのチャンクに分割し、M5.Speaker (channel 1) の
//      2スロットキューイング (isPlaying < 2) を使ってギャップレス連続再生
//   3. 声（TTS）が使えないとき・合成に失敗したときは、発話を飛ばす（DLS-234: LittleFS を無くしたので WAV 連結の予備は無い。
//      DLS-194 から LittleFS の中身は空で、予備は鳴っていなかった。play_phrase_wav_fallback は理由を 1 行ログに出すだけ）
//   4. 終端ゼロフラッシュによる DMA 残留音抑止

#include "voice_player.h"
#include "serial_say_core.h"
#include "voice_dsp.h"
#include "board.h"

#include <cstdio>
#include <cstring>
#include <atomic>
#include <algorithm>
#include <M5Unified.hpp>

#include "esp_check.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#if CONFIG_NK_BOARD_STACKCHAN
#include "subtitle.h"          // DLS-284: 字幕。StackChan のビルドだけ（nonkiai-stackchan-dev ab4668f の移し）
#include "stackchan_head.h"    // DLS-284: 首の動き（歌の流れに合わせる）。同上
#endif

#include "nk_tts.h"
#if CONFIG_NK_BOARD_STACKCHAN
#include "nk_sing.h"           // DLS-284: 歌詞の字幕（sing_lyrics_begin が曲を解析する）
#include "nk_en_lyrics.h"      // DLS-320: 英字の歌詞の英語の曲の字幕（書いた語）
#endif
#include "boot_progress.h"
#include "voice_config.h"
#include "filler_table.h"
#include "phrase_table.h"      // DLS-307: 言語ごとの決まり文句
#include "listen_messages.h"   // DLS-338: 物語の前置き・題名・本文
#include "imu_sampler.h"
#include "trivia_table.h"
#include "task_stack_sizes.h"

namespace {

constexpr char kTag[] = "nk-voice";
constexpr uint32_t kExpectedSampleRate = 16000; // 診断ログの ms 換算（[BODY ONSET] / [BODY TAIL SILENCE]）だけが使う。声の出力は kTtsSampleRate
constexpr uint32_t kTtsSampleRate = 22050; // sanoTTS-jp の出力レート（本文もフィラーも TTS で合成するので全て 22,050 Hz）
constexpr uint32_t kFillerPauseMs = 200; // DLS-035: フィラーと本文の間
constexpr int kVoiceChannel = 1; // 誘導音(kCueChannel=0)と干渉しないチャンネル
constexpr uint32_t kEnvelopePeriodUs = 20000;
// The longest one-shot filler is 2.37 s including its pause; 256 slots
// retain 5.12 s while keeping the BLE-sensitive internal RAM footprint small.
constexpr size_t kEnvelopeSlots = 256;
struct EnvelopeSlot {
    std::atomic<uint32_t> tick{UINT32_MAX};
    std::atomic<uint16_t> level{0};
};
static EnvelopeSlot s_envelope[kEnvelopeSlots];
static int64_t s_audio_next_us = 0; // voice task only

static void publish_envelope(const int16_t *samples, size_t count, int64_t start_us, uint32_t sample_rate) {
    // 10 ms windows keep the work bounded even for a whole filler WAV.
    for (size_t offset = 0; offset < count; offset += 160) {
        const size_t n = std::min<size_t>(160, count - offset);
        uint32_t sum = 0;
        for (size_t i = 0; i < n; ++i) {
            const int32_t value = samples[offset + i];
            sum += static_cast<uint32_t>(value < 0 ? -value : value);
        }
        const uint32_t tick = static_cast<uint32_t>((start_us + static_cast<int64_t>(offset) * 1000000 / sample_rate) / kEnvelopePeriodUs);
        auto &slot = s_envelope[tick % kEnvelopeSlots];
        const uint16_t level = static_cast<uint16_t>(sum / n);
        const uint16_t prior = slot.tick.load(std::memory_order_relaxed) == tick
            ? slot.level.load(std::memory_order_relaxed) : 0;
        slot.level.store(std::max(level, prior), std::memory_order_relaxed);
        slot.tick.store(tick, std::memory_order_release);
    }
}

// キューに積んだ音が鳴り終わる予想時刻（22,050 Hz 換算。playRaw はブロックしても先頭は max(終わり, 呼んだ時刻)）
static int64_t s_nk_play_end_us = 0;

// ---- DLS-221: 声の EQ（B）と、利得の組み替え＋リミッタ（A）。DLS-246: 音量を ES8311 の REG32 で下げる鎖 ----
// 信号の鎖と計算は voice_dsp.h の冒頭を参照。ここは、設定の取り込み・ES8311 の REG32・M5 の音量・PCM への適用・統計の出力だけ。
// 設定は発話の頭（スピーカーが鳴っていない合間）に 1 回だけ取り込む。REG32 とソフトの利得は必ず組で替え、
// 発話の途中では変えない（片方だけ先に変わって一瞬大きく鳴ることがない。EQ の入切・量も境目 = 発話の頭だけで替わる）。
// 合図音（M5.Speaker.tone）は M5Unified の中で作られるのでこの処理の外。合図音の大きさも「M5 の減衰 × DAC 利得」で決まり、計画どおり
// （M5 の音量 255・REG32 = 音量に合わせた値）なら旧い鎖の G_old(v) と 0.5 dB 以内（リミッタ入で v >= 164 のときだけ、REG32 の上限
// （M5 × DAC <= 1）で止まる。旧い鎖で割れて潰れていた分）。
constexpr uint8_t kDacVolumeReg = 0x32;                  // ES8311 REG32: DAC 音量
static std::atomic<uint32_t> s_dsp_req{0};               // 要求（BLE・NVS から。nk::dsp::pack_request）。0 = どちらも切
static nk::dsp::VoiceDsp s_dsp;                          // 声の PCM に使う。EQ・リミッタの状態は nk_voice タスクだけが進める
static uint8_t s_reg32 = nk::dsp::kDacRegMax;            // ES8311 の REG32 の今の値（Speaker.begin のたびに M5Unified が 0xFF へ戻す）
#if CONFIG_NK_BOARD_STOPWATCH
// StopWatch: M5Unified が Speaker.begin のたびに書く REG32 の値（+6 dB）。board.cpp が M5.Speaker の magnification を 20 にしているので、
// 後ろの利得 m5_gain(v, 20) × dac_gain(0xCB) は、AtomS3R の旧い鎖 old_chain_gain(v, 1) = m5_gain(v, 1) × dac_gain(0xFF) と同じになる
// （20 = 10^((0xFF − 0xCB) × 0.5 / 20)。同じ音量の値が、同じデジタルの利得になる）。
constexpr uint8_t kStopwatchDacReg = 0xCB;
#endif
// s_reg32 が実際の値と確かめられているか。書いた後に読み戻せない・読み直しもできないと、レジスタは新しい値になっているかもしれず、
// 旧い値（とそれに合わせた計画）を前提にできない。分からない間は、旧い鎖（M5 の音量 = v）・補償なし（1 倍）・リミッタの上限は
// REG32 = 0xFF（いちばん大きい DAC 利得）でも割れない値にして、次の機会に読み直して確かめる（dsp_effective_reg）。
static bool s_reg32_known = true;
static uint8_t s_spk_mag = 1;                            // M5.Speaker.config().magnification（Echo Base / EchoS3R は 1）
static uint8_t s_dsp_live_volume = 255;                  // set_live を作った時点の M5 の音量・論理音量・REG32（変わったときだけ作り直す）
static uint8_t s_dsp_live_logical = 255;
static uint8_t s_dsp_live_reg = 0;
static std::atomic<bool> s_dsp_busy(false);
// 音量。保存値（NVS・BLE・画面・serial の 0〜255）の意味の「論理音量」と、M5.Speaker に入れる音量（物理）は別。ES8311 の板では物理の M5 の音量は
// 255（または消音の 0、または旧い鎖の値）で、論理音量の分は REG32 が下げる（nk::dsp::plan_chain）。
// 音量を上げる変更は REG32 を書き直せる場所（発話の頭と Speaker.begin の後）まで s_volume_pending に置いて遅らせ、dsp_reconcile が REG32 と
// 一緒に入れる（nk::dsp::volume_change_immediate の説明）。下げる変更は、基準（s_base_m5, s_base_v）から M5 の音量を比例して下げ、すぐ効かせる。
// s_vol_applied / s_volume_pending / s_base_* と M5 の音量の更新は s_vol_mux で組にして守る（BLE・serial・聞き取りのタスクと発話の頭が別のタスク）。
static std::atomic<bool> s_dsp_guard(false);
static portMUX_TYPE s_vol_mux = portMUX_INITIALIZER_UNLOCKED;
static std::atomic<uint8_t> s_vol_applied{255};          // 鎖が今実現している論理音量（M5 の音量ではない）
static int s_volume_pending = -1;                        // 遅らせている音量の引き上げ（0〜255）。-1 = なし
static uint8_t s_base_m5 = 255;                          // 最後に鎖を合わせたときの M5 の音量と、そのときの論理音量。下げる変更はここから比例させる
static uint8_t s_base_v = 255;
static int64_t s_dsp_us = 0;                             // 1 発話の DSP の所要時間
static int16_t *s_dsp_scratch = nullptr;                 // 永続の PCM（フィラー）を処理して渡す作業領域。最長のフィラー 1 本分
static size_t s_dsp_scratch_cap = 0;

// dsp_reconcile の「M5 のデジタルの音量だけ」の枝（StackChan・StopWatch）がログに出す注記
#if CONFIG_NK_BOARD_STOPWATCH
#define NK_DIGITAL_CHAIN_NOTE "StopWatch: M5 のデジタルの音量だけ。REG32 は M5Unified の固定値 0xCB"
#else
#define NK_DIGITAL_CHAIN_NOTE "StackChan: M5 のデジタルの音量だけ。REG32 なし"
#endif

// 利得の計算に使う REG32。確かめられていなければ、いちばん大きい DAC 利得（0xFF）を前提にする（実際の値はそれ以下なので、割れない側）。
static uint8_t dsp_effective_reg() {
#if CONFIG_NK_BOARD_STACKCHAN
    // DLS-281: StackChan の AW88298 に、ES8311 の REG32 のような DAC の利得は無い（M5Unified が決めた固定の設定で、音量は M5 のデジタルの音量だけ）。
    // 後ろの利得は M5 の減衰だけ（DAC の利得は 1 倍 = 0 dB の値）として数える。0xFF（+32 dB）で数えると、リミッタ入のとき上限が 1/40 に下がり、声がつぶれる。
    return nk::dsp::kDacRegUnity;
#elif CONFIG_NK_BOARD_STOPWATCH
    // StopWatch の ES8311 の REG32 は、M5Unified が Speaker.begin のたびに固定の 0xCB（+6 dB）を書く（M5Unified の _speaker_enabled_cb_stopwatch）。
    // このアプリは REG32 を書き換えない（音量は StackChan と同じく M5 のデジタルの音量だけで掛ける。下の dsp_reconcile）ので、後ろの DAC の利得はいつもこの値。
    return kStopwatchDacReg;
#else
    return s_reg32_known ? s_reg32 : nk::dsp::kDacRegMax;
#endif
}

static void dsp_refresh_live() {
    const uint8_t m5 = M5.Speaker.getVolume();            // 後ろの鎖が実際に掛ける M5 の音量（255 / 0 / 旧い鎖の値）
    const uint8_t v = s_vol_applied.load();               // 論理音量（旧い鎖の総利得・割れる標本の数え方に使う）
    const uint8_t reg = dsp_effective_reg();
    if (m5 == s_dsp_live_volume && v == s_dsp_live_logical && reg == s_dsp_live_reg) return;
    s_dsp_live_volume = m5;
    s_dsp_live_logical = v;
    s_dsp_live_reg = reg;
    const float down = nk::dsp::m5_gain(m5, s_spk_mag) * nk::dsp::dac_gain(reg);  // M5 の減衰 × DAC 利得（リミッタより後ろの鎖）
    // リミッタが要るのは、リミッタの後ろの利得が 1 倍を超えるか、ソフトの利得が 1 倍を超える（int16 に収まらない）とき。
    s_dsp.set_live(nk::dsp::limiter_ceiling(m5, s_spk_mag, reg), down > 1.0f || s_dsp.config().gain > 1.0f);
#if CONFIG_NK_BOARD_STACKCHAN
    s_dsp.set_would_clip_level(0);                        // ES8311 の旧い鎖が無いので、「旧い鎖で割れる標本」は数えない
#elif CONFIG_NK_BOARD_STOPWATCH
    // StopWatch の鎖は、いつも「M5 の音量 = v、REG32 = 0xCB」（AtomS3R の旧い鎖と同じ利得）。後ろの利得が 1 倍を超える音量（v >= 164）で割れる標本を数える。
    s_dsp.set_would_clip_level(down > 1.0f ? static_cast<int>(32768.0f / down) : 0);
#else
    const float g_old = nk::dsp::old_chain_gain(v, s_spk_mag);
    s_dsp.set_would_clip_level(g_old > 1.0f ? static_cast<int>(32768.0f / g_old) : 0);
#endif
}

// 遅らせている音量の引き上げ（なければ -1）。
static int dsp_peek_pending_volume() {
    portENTER_CRITICAL(&s_vol_mux);
    const int pending = s_volume_pending;
    portEXIT_CRITICAL(&s_vol_mux);
    return pending;
}

// M5.Speaker.setVolume を呼ぶのは、この関数だけ（音量の唯一の入口）。s_vol_mux の中で呼ぶ。
static void dsp_set_m5_volume_locked(uint8_t m5) {
    if (M5.Speaker.getVolume() != m5) M5.Speaker.setVolume(m5);
}

// 鎖を旧い鎖（M5 の音量 = v、REG32 は 0xFF）として記録し、M5 の音量を今の音量 v へ戻す。M5Unified が REG32 を 0xFF へ戻す前（Speaker.begin の前と、
// Speaker.end の前）に呼ぶ。基準を (v, v) に付け替えるので、以後の下げる変更は M5 の音量 = v（旧い鎖）で効く。
static void dsp_chain_to_old() {
    portENTER_CRITICAL(&s_vol_mux);
    const uint8_t v = s_vol_applied.load();
    dsp_set_m5_volume_locked(v);
    s_base_m5 = v;
    s_base_v = v;
    portEXIT_CRITICAL(&s_vol_mux);
}

// 合わせた鎖（実現した音量 v_real・そのときの M5 の音量 m_real）を、音量の状態と M5 に入れる。鎖を合わせている間に来た要求も、ここで最新の
// 要求として取り込む（古い値で新しい要求を上書きしない。nk::dsp::commit_volume）。基準は、実現した鎖に付け替える。
static nk::dsp::VolumeCommit dsp_commit_chain(uint8_t v_real, uint8_t m_real, bool queue_empty) {
    portENTER_CRITICAL(&s_vol_mux);
    const int latest = s_volume_pending >= 0 ? s_volume_pending : s_vol_applied.load();
    const nk::dsp::VolumeCommit k = nk::dsp::commit_volume(latest, v_real, m_real, M5.Speaker.getVolume(), queue_empty);
    dsp_set_m5_volume_locked(k.m5);
    s_vol_applied.store(k.applied);
    s_volume_pending = k.pending;
    s_base_m5 = m_real;
    s_base_v = v_real;
    portEXIT_CRITICAL(&s_vol_mux);
    return k;
}

// 再生が残っていない（キューが空）。isPlaying() は全チャンネル（声と合図音）の積み残しを数える。
static bool dsp_queue_empty() { return M5.Speaker.isPlaying() == 0; }

// 今の要求と音量から、EQ・ソフトの利得・リミッタ・REG32・M5 の音量を決めて合わせる。スピーカーが鳴っていない合間にだけ呼ぶ。
// i2c_ok: ES8311 の I2C を触ってよい（呼び出し側が IMU を止めてある）。偽なら REG32 は替えず、今の REG32 に合う鎖にする。
// 順序: REG32 を先に書いて読み戻し、確かめてから M5 の音量を入れる（REG32 を下げてから M5 を 255 へ上げる。途中でも後ろの利得は旧い値と新しい値の
// 大きいほうを超えない）。確かめられなければ旧い鎖（M5 の音量 = v、REG32 は 0xFF として見る）に戻す。
static void dsp_reconcile(bool i2c_ok, const char *why) {
    if (s_dsp_busy.exchange(true)) return;  // 別のタスクが合わせている最中
    struct Release { ~Release() { s_dsp_busy.store(false); } } release;
    const uint32_t req = s_dsp_req.load();
    nk::dsp::VoiceDsp::Config c;
    c.limiter = nk::dsp::request_limiter(req);
    c.eq = nk::dsp::request_eq(req);
    c.eq_cut_db = nk::dsp::request_eq_cut_db(req);
    s_spk_mag = M5.Speaker.config().magnification;
#if CONFIG_NK_BOARD_STACKCHAN || CONFIG_NK_BOARD_STOPWATCH
    // StopWatch のビルドもこの枝（ES8311 はあるが、REG32 は M5Unified の固定値のまま触らない。dsp_effective_reg の説明）。以下は StackChan の説明。
    // DLS-281: StackChan の AW88298 は M5Unified が初期化する（nonkiai-stackchan-dev の voice_player.cpp の dsp_reconcile と同じ組み立て）。ES8311 の REG32 は無いので、
    // I2C は使わない（i2c_ok は見ない）。音量は M5 のデジタルの音量（M5.Speaker.setVolume）だけで掛け、論理音量 v をそのまま M5 の音量にする（M5 の音量 = v。
    // Speaker.begin / end をまたいでも変わらないので、スピーカーが止まっている間も同じ）。ソフトの利得は足さない（リミッタ・EQ は設定どおり PCM に掛かる）。
    // 遅らせていた音量の引き上げ（リミッタ入のとき、または再生が残っているとき）は、この関数で最新の要求として取り込む（dsp_commit_chain）。
    (void)i2c_ok;
    const int pending = dsp_peek_pending_volume();
    const uint8_t volume = pending >= 0 ? static_cast<uint8_t>(pending) : s_vol_applied.load();
    const uint8_t m5_before = M5.Speaker.getVolume();
    const nk::dsp::VolumeCommit commit = dsp_commit_chain(volume, volume, dsp_queue_empty());
    const uint8_t m5_after = M5.Speaker.getVolume();
    c.gain = 1.0f;
    c.ceiling = nk::dsp::kCeiling;
    s_dsp.configure(c);
    s_dsp_live_reg = static_cast<uint8_t>(~dsp_effective_reg());  // set_live を作り直させる
    dsp_refresh_live();
    s_dsp_guard.store(c.limiter);
    if (c.limiter || c.eq || m5_before != m5_after) {
        ESP_LOGI(kTag, "[DSP] %s: 音量=%u M5 の音量=%u -> %u（" NK_DIGITAL_CHAIN_NOTE "）リミッタ=%s EQ=%s（5 kHz を -%u dB）%s",
                 why, (unsigned)commit.applied, (unsigned)m5_before, (unsigned)m5_after, c.limiter ? "入" : "切", c.eq ? "入" : "切", (unsigned)c.eq_cut_db,
                 commit.pending >= 0 ? " ※音量の引き上げは次の機会に取り込む" : "");
    }
#else
    // スピーカーが止まっている（Speaker.end の後・begin の前）間は、次の begin（M5Unified が playRaw / tone の中で暗黙に呼ぶものも含む）が REG32 を 0xFF へ
    // 戻すので、計画の REG32 を前提にできない。I2C も使わず、旧い鎖（M5 の音量 = v、REG32 は 0xFF として見る）にしておく。止まっている間に M5 の音量を
    // 255 へ上げると、そのあと暗黙に begin されたとき 255 × 0xFF = 2.45 倍で鳴る。
    const bool spk_up = M5.Speaker.isRunning();
    if (!spk_up) s_reg32_known = false;
    const uint8_t v_app = s_vol_applied.load();                    // 鎖が今実現している論理音量
    const int pending = dsp_peek_pending_volume();                 // 遅らせていた音量の引き上げ（なければ -1）
    const uint8_t v_plan = pending >= 0 ? static_cast<uint8_t>(pending) : v_app;   // 計画は、これから入れる音量で立てる
    const nk::dsp::ChainPlan plan = nk::dsp::plan_chain(v_plan, s_spk_mag, c.limiter);
    const uint8_t reg_before = s_reg32;
    const bool known_before = s_reg32_known;
    const uint8_t m5_before = M5.Speaker.getVolume();
    int reg_read = -1;  // 読み直して確かめた値（確かめていないときは -1）
    bool io_failed = false;
    // ES8311 を触るのは、スピーカーが動いていて、音量 0 以外のとき（音量 0 は M5 の音量 0 で消音するので、REG32 は何でもよく、触らない）。REG32 を読んで確かめ（M5Unified が
    // Speaker.begin のたびに 0xFF へ戻す。勝手に戻っていたら M5 の音量 255 × 0xFF = 2.45 倍になる）、計画の値と違えば書いて読み戻す。
    if (i2c_ok && plan.m5 != 0 && spk_up) {
        // IMU の読み出しが終わるのを待つ（終わらなければ I2C を触らない。次の機会に合わせる）
        const bool imu_idle = nk_imu_wait_idle(100);
        for (int i = 0; imu_idle && i < 60 && !dsp_queue_empty(); ++i) vTaskDelay(pdMS_TO_TICKS(5));  // 合図音が鳴り終わるまで最大 300 ms
        if (imu_idle && dsp_queue_empty()) {
            // 実際の値は、読み直せたときだけ「確かめられた」とする。読めなければ分からないものとして、下で計画の値を書き直す。
            uint8_t actual = 0;
            if (nk_board_codec_read_reg(kDacVolumeReg, &actual)) {
                if (s_reg32_known && actual != s_reg32) {
                    ESP_LOGW(kTag, "[DSP] REG32 が想定（0x%02X）と違った: 0x%02X（Speaker.begin で戻った）", s_reg32, actual);
                }
                s_reg32 = actual;
                s_reg32_known = true;
            } else {
                s_reg32_known = false;
            }
            if ((!s_reg32_known || s_reg32 != plan.reg32) && !dsp_queue_empty()) {
                // 読んでいる間に鳴り始めた（合図音）: 鳴っている音の後ろの利得を動かさない。REG32 は替えず、次の機会に合わせる。
                io_failed = true;
            } else if (!s_reg32_known || s_reg32 != plan.reg32) {
                uint8_t rb = 0;
                bool wrote = false;
                const bool verified = nk_board_codec_write_reg(kDacVolumeReg, plan.reg32, &rb, &wrote);   // 書いて、読み戻した
                if (verified) {
                    s_reg32 = rb;                      // 読み戻せた値が実際の値（書いた値と違えば、書き込みが効いていない）
                    s_reg32_known = true;
                    if (rb != plan.reg32) io_failed = true;
                } else {
                    // 書けなかった、または書けたが読み戻せなかった（wrote = true: 新しい値になっているかもしれない）。
                    // もう一度読んで確かめる。読めなければ実際の値は分からない（旧い値を前提にしない）。
                    io_failed = true;
                    if (nk_board_codec_read_reg(kDacVolumeReg, &actual)) {
                        s_reg32 = actual;
                        s_reg32_known = true;
                    } else {
                        s_reg32_known = false;
                    }
                }
            }
            reg_read = s_reg32_known ? static_cast<int>(s_reg32) : -1;
        } else {
            io_failed = true;
        }
    }
    const bool queue_empty = dsp_queue_empty();   // M5 の音量を入れる直前の確認
    const uint8_t reg_eff = dsp_effective_reg();
    // 計画を実現できたか: 消音（M5 の音量 0）か、確かめられた REG32 が計画の値。
    const auto matches = [&](const nk::dsp::ChainPlan &p) { return p.m5 == 0 || (s_reg32_known && s_reg32 == p.reg32); };
    uint8_t v_real, m_real;
    float soft_gain;
    if (matches(plan)) {
        v_real = v_plan;
        m_real = plan.m5;
        soft_gain = plan.gain;
    } else {
        // 引き上げの計画（v_plan）は実現できなかった。今の音量（v_app）の計画が実現している（REG32 がその値のまま）なら、その鎖のまま（引き上げは保留。
        // M5 の音量もソフトの利得も動かさない）。
        const nk::dsp::ChainPlan plan_app = nk::dsp::plan_chain(v_app, s_spk_mag, c.limiter);
        if (pending >= 0 && matches(plan_app)) {
            v_real = v_app;
            m_real = plan_app.m5;
            soft_gain = plan_app.gain;
        } else {
            // どちらの計画も実現できていない（REG32 を書けない・不明・書き込みが効かない・鳴り始めて触らなかった・IMU が idle にならない・勝手に戻っていた）:
            // 旧い鎖に戻す。M5 の音量は、実際の REG32（確かめられていなければ 0xFF）で旧い鎖の総利得 G_old(v) を超えない値（REG32 = 0xFF なら v）。
            // ソフトの利得は足さない。遅らせていた引き上げは、旧い鎖と同じ扱い（リミッタ切で、REG32 が 0xFF と確かめられた・分からない）のときだけ、
            // 再生が残っていなければ入れる。それ以外（実際の REG32 が下がっている・リミッタ入）は、REG32 を計画の値まで書けるまで保留のまま次の機会に取り込む。
            const bool old_chain = !c.limiter && reg_eff == nk::dsp::kDacRegMax;
            v_real = (pending >= 0 && old_chain && queue_empty) ? v_plan : v_app;
            m_real = nk::dsp::m5_for_reg(v_real, reg_eff);
            soft_gain = 1.0f;
        }
    }
    const nk::dsp::VolumeCommit commit = dsp_commit_chain(v_real, m_real, queue_empty);
    const uint8_t m5_after = M5.Speaker.getVolume();
    // ソフトの利得は、実現した鎖に合わせる（計画どおりなら計画の値、旧い鎖に戻したときは 1 倍）。実際の値が確かめられていないときは effective_reg = 0xFF で、
    // 補償は 1 倍: 実際の REG32 が 0xFF 以下のどれでも割れない（小さくなるだけ）。リミッタの上限も 0xFF でも割れない値になる。
    c.gain = soft_gain;
    c.ceiling = nk::dsp::kCeiling;
    s_dsp.configure(c);
    s_dsp_live_reg = static_cast<uint8_t>(~dsp_effective_reg());  // set_live を作り直させる
    dsp_refresh_live();
    // 鎖が REG32 で下げられている・リミッタが入っている間は、音量を上げる変更を遅らせる（nk::dsp::volume_change_immediate）。リミッタ切で REG32 が
    // 0xFF と確かめられた（音量 254 以上）か分からない間は、旧い鎖と同じ（すぐ効かせる）。
    s_dsp_guard.store(c.limiter || (s_reg32_known && s_reg32 != nk::dsp::kDacRegMax));
    if (pending >= 0 && commit.pending == pending) {
        // 保留のまま残った（再生が残っていて M5 の音量を上げられなかった・REG32 を計画の値にできなかった）。applied は実際に鳴っている音量まで
        ESP_LOGW(kTag, "[DSP] 音量 %u への引き上げは入れなかった（%s）。今は %u のまま、次の機会（次の発話の頭か Speaker.begin の後）に取り込む",
                 (unsigned)pending, queue_empty ? "REG32 を計画の値にできていない" : "再生が残っている", (unsigned)commit.applied);
    } else if (pending >= 0 && commit.applied > v_app) {
        ESP_LOGI(kTag, "[DSP] 遅らせていた音量の引き上げを入れた: %u -> %u（M5 の音量 %u、REG32 0x%02X。REG32 を書き直せる発話の頭で替える）",
                 (unsigned)v_app, (unsigned)commit.applied, (unsigned)m5_after, (unsigned)s_reg32);
    }
    if (c.limiter || c.eq || s_reg32 != nk::dsp::kDacRegMax || reg_before != s_reg32 || io_failed || !s_reg32_known || !known_before
        || m5_before != m5_after) {
        char read_text[16], reg_text[16];
        if (reg_read >= 0) std::snprintf(read_text, sizeof read_text, "0x%02X", reg_read);
        else std::snprintf(read_text, sizeof read_text, "なし");
        if (s_reg32_known) std::snprintf(reg_text, sizeof reg_text, "0x%02X", (unsigned)s_reg32);
        else std::snprintf(reg_text, sizeof reg_text, "不明");
        ESP_LOGI(kTag, "[DSP] %s: 音量=%u M5 の音量=%u -> %u REG32 0x%02X -> %s（読み直し %s）リミッタ=%s EQ=%s（5 kHz を -%u dB）ソフトの利得 %.2f 倍（%+.1f dB）%s%s",
                 why, (unsigned)commit.applied, (unsigned)m5_before, (unsigned)m5_after, (unsigned)reg_before, reg_text, read_text,
                 c.limiter ? "入" : "切", c.eq ? "入" : "切", (unsigned)c.eq_cut_db, (double)c.gain, 20.0 * std::log10((double)c.gain),
                 io_failed ? " ※ES8311 を書き換えなかった・書けなかった" : "",
                 s_reg32_known ? "" : " ※実際の値が分からないので、旧い鎖（M5 の音量 = v）・補償なし・上限は REG32=0xFF でも割れない値（次の機会に確かめ直す）");
    }
#endif  // CONFIG_NK_BOARD_STACKCHAN
}

// 発話の頭（IMU を止めて idle を待ってから）に呼ぶ。設定の取り込みと、1 発話の統計の初期化。
static void dsp_begin_utterance() {
    s_dsp_us = 0;
    dsp_reconcile(true, "発話の頭");
    s_dsp.reset_stats();
}

// 1 発話の PCM の統計を 1 行出す（切のときも、PCM の山と、旧い鎖なら割れた標本の数は出す）。
static void dsp_log_utterance() {
    const auto &st = s_dsp.stats();
    if (st.samples == 0) return;
    const double audio_s = static_cast<double>(st.samples) / kTtsSampleRate;
    ESP_LOGI(kTag, "[DSP] 発話の PCM %u 標本（%.2f s）: 入力の山 %.3f FS / 出力の山 %.3f FS、旧い鎖（REG32=0xFF・ソフトの処理なし）で ES8311 が割れる標本 %u（%.2f %%）、"
             "リミッタが働いた標本 %u、処理の時間 %.1f ms（音声の %.2f %%）",
             (unsigned)st.samples, audio_s, st.peak_in / 32768.0, st.peak_out / 32768.0, (unsigned)st.would_clip,
             100.0 * st.would_clip / st.samples, (unsigned)st.engaged, s_dsp_us / 1000.0, 100.0 * (s_dsp_us / 1e6) / audio_s);
}

// 声の PCM に EQ・利得・リミッタを掛ける。samples は呼び出し側のリングで、書き換えてよい。切のときは触らない（統計だけ取る）。
static void dsp_process(int16_t *samples, size_t count, uint32_t sample_rate) {
    const int64_t t0 = esp_timer_get_time();
    dsp_refresh_live();
    if (s_dsp.active()) s_dsp.process(samples, count, sample_rate);
    else s_dsp.observe(samples, count);
    s_dsp_us += esp_timer_get_time() - t0;
}

// 永続の PCM（フィラー）を処理して渡すための作業領域。最長のフィラー 1 本分を最初に 1 回だけ取る。取れなければ nullptr。
static int16_t *dsp_scratch(size_t count);

// samples は playRaw が読み終わるまで呼び出し側が保持する（playRaw は写さない）。sample_rate は TTS の合成音なら 22,050 Hz（既定）。
// DSP を通さない出口（処理済み・無音）。
static bool play_voice_pcm_raw(const int16_t *samples, size_t count, uint32_t sample_rate = kTtsSampleRate) {
    const int64_t now_us = esp_timer_get_time();
    const bool active = M5.Speaker.isPlaying(kVoiceChannel) != 0;
    const int64_t start_us = active ? std::max(now_us, s_audio_next_us) : now_us;
    {
        const int64_t t_call = esp_timer_get_time();
        s_nk_play_end_us = std::max(s_nk_play_end_us, t_call) + static_cast<int64_t>(count) * 1000000 / sample_rate;
    }
    const bool accepted = M5.Speaker.playRaw(samples, count, sample_rate,
                                               false, 1, kVoiceChannel, false);
    if (accepted) {
        publish_envelope(samples, count, start_us, sample_rate);
        s_audio_next_us = start_us + static_cast<int64_t>(count) * 1000000 / sample_rate;
    }
    return accepted;
}

// 声の PCM の出口。呼び出し側のリング（書き換えてよい）を DSP に通してから鳴らす。
static bool play_voice_pcm(int16_t *samples, size_t count, uint32_t sample_rate = kTtsSampleRate) {
    dsp_process(samples, count, sample_rate);
    return play_voice_pcm_raw(samples, count, sample_rate);
}

// 無音（全部 0）。DSP は通さず、EQ の遅れとリミッタの利得だけ戻す（文の間・発話の終わり）。
static bool play_voice_pcm_silence(const int16_t *zeros, size_t count) {
    s_dsp.reset_state();
    return play_voice_pcm_raw(zeros, count);
}

// 永続の PCM（起動時に合成してためたフィラー。書き換えない）。DSP が要るときだけ作業領域へ写して通す。
static bool play_voice_pcm_shared(const int16_t *samples, size_t count, uint32_t sample_rate = kTtsSampleRate) {
    dsp_refresh_live();
    if (!s_dsp.active()) {
        s_dsp.observe(samples, count);
        return play_voice_pcm_raw(samples, count, sample_rate);
    }
    int16_t *scratch = dsp_scratch(count);
    if (scratch == nullptr) {
        // 処理（補償の利得・リミッタ・EQ）を飛ばして流すと、変えた DAC の利得のまま未処理の PCM が鳴る（小さくなる、またはリミッタを通らず割れる）。
        // 流さずに false を返す。呼び出し側は、フィラーを飛ばして本文へ進む（先頭の合図の文は本文として合成する）。
        ESP_LOGW(kTag, "[DSP] フィラーの作業領域が取れない: 処理を飛ばして流さず、このフィラーは鳴らさない（本文へ進む）");
        return false;
    }
    std::memcpy(scratch, samples, count * sizeof(int16_t));
    dsp_process(scratch, count, sample_rate);
    return play_voice_pcm_raw(scratch, count, sample_rate);
}

// DLS-019 / DLS-020: 再生バッファ
constexpr size_t kChunkSamples = 512;
constexpr size_t kRingCount = 3;
static int16_t s_pcm_chunk_ring[kRingCount][kChunkSamples];
static size_t  s_chunk_ring_idx = 0;

static QueueHandle_t s_voice_queue = nullptr;
static std::atomic<bool> s_playing(false);
static std::atomic<bool> s_voice_init_done(false);
static SemaphoreHandle_t s_audio_mutex = nullptr;
static bool s_listen_owned = false; // protected by s_audio_mutex
// stt32 DLS-1082: 起動語の待受が s_listen_owned を持っている間だけ true（s_audio_mutex で保護）。待受の持ち主は発話を拒否せず
// キューに残し、待受側が listen_release で譲る。聞き取り（1 回タップ）の持ち主では false のまま（従来どおり拒否）。
static bool s_listen_standby = false;
static std::atomic<bool> s_listen_yield(false); // a speech/cue needs the speaker: the standby owner should release
static bool s_model_write_owned = false; // 同じ音声ロックで保護
static std::atomic<bool> s_worker_busy(false); // includes dequeue -> playback

class VoiceAudioGuard {
public:
    VoiceAudioGuard() { if (s_audio_mutex) xSemaphoreTake(s_audio_mutex, portMAX_DELAY); }
    ~VoiceAudioGuard() { if (s_audio_mutex) xSemaphoreGive(s_audio_mutex); }
};
static std::atomic<uint32_t> s_tracked(NK_SPEECH_IDLE);
static uint32_t s_next_speech_ticket = 0; // serialized queued producers
static void cancel_tracked() {
    auto expected = s_tracked.load();
    while ((expected & 3u) == NK_SPEECH_PENDING
           && !s_tracked.compare_exchange_weak(expected, (expected & ~3u) | NK_SPEECH_CANCELLED)) {}
}
static std::atomic<bool> s_abort_requested(false);

// 終端ゼロフラッシュ
static void flush_silence_and_wait(void) {
    while (M5.Speaker.isPlaying(kVoiceChannel) && !s_abort_requested.load()) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (!s_abort_requested.load()) {
        static const int16_t silence[512] = {0};
        play_voice_pcm_silence(silence, sizeof(silence) / sizeof(silence[0]));
        while (M5.Speaker.isPlaying(kVoiceChannel)) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

// DLS-023: HTS ストリーミング再生コンテキスト
struct HtsPlayStreamCtx {
    size_t prebuf_threshold = 0;
    size_t total_buffered = 0;
    bool playback_started = false;
#if CONFIG_NK_BOARD_STACKCHAN
    int *underruns = nullptr;
    bool conversation = false;   // 会話の返事（nk_synthesize_conversation）。長い返事は先行と投入を大きくする
    bool long_preroll = false;
#endif
    uint32_t t_request = 0;
    uint32_t t_first_play = 0;
    // DLS-031: フィラー再生終了予定時刻 (t_request 基準の相対 ms)。フィラー無しの経路では 0。
    uint32_t filler_end_ms = 0;
#if CONFIG_NK_BOARD_STACKCHAN
    bool lead_filler = false;   // 本文の前にフィラーを鳴らし済み（分割する返事のフィラー nk_split_filler を重ねない）
#endif
    std::vector<int16_t> prebuf;
    // DLS-033 (診断ログ): 本文 PCM の先頭無音・末尾無音を、本文全体を保持せずに計測する。
    // コールバックをまたいで通し番号を進め、最後に |x| > 500 を観測したグローバル位置だけ覚える。
    size_t onset_samples_seen = 0;
    bool onset_logged = false;
    int64_t last_loud_sample_index = -1;  // 未観測なら -1
};

// チャンクを M5.Speaker にキューイング（isPlaying < 2 で先行挿入）
static bool queue_pcm_to_speaker(const int16_t *samples, size_t count) {
    size_t offset = 0;
    while (offset < count && !s_abort_requested.load()) {
        const size_t n = std::min(kChunkSamples, count - offset);
        int16_t *dst = s_pcm_chunk_ring[s_chunk_ring_idx];
        std::memcpy(dst, samples + offset, n * sizeof(int16_t));

        while (M5.Speaker.isPlaying(kVoiceChannel) >= 2) {
            if (s_abort_requested.load()) return false;
            vTaskDelay(pdMS_TO_TICKS(1));
        }

        play_voice_pcm(dst, n);
        s_chunk_ring_idx = (s_chunk_ring_idx + 1) % kRingCount;
        offset += n;
    }
    return !s_abort_requested.load();
}

static bool hts_stream_consumer_cb(const int16_t *samples, size_t count,
                                   size_t total_estimated_samples, void *user_ctx) {
    auto *ctx = static_cast<HtsPlayStreamCtx *>(user_ctx);
    if (s_abort_requested.load()) return false;

    // DLS-033 (診断ログ): 先頭無音・末尾無音の計測。本文全体は保持せず、通し番号と
    // 最後に |x| > 500 だったグローバル位置だけを追跡する（音声データそのものは変更しない）。
    for (size_t i = 0; i < count; ++i) {
        int32_t av = samples[i] < 0 ? -static_cast<int32_t>(samples[i]) : static_cast<int32_t>(samples[i]);
        if (av > 500) {
            if (!ctx->onset_logged) {
                ctx->onset_logged = true;
                const size_t onset_idx = ctx->onset_samples_seen + i;
                const float onset_ms = (float)onset_idx * 1000.0f / (float)kExpectedSampleRate;
                ESP_LOGI(kTag, "[BODY ONSET] first |x|>500 at sample %u (%.1f ms from body start)",
                         (unsigned)onset_idx, onset_ms);
            }
            ctx->last_loud_sample_index = (int64_t)(ctx->onset_samples_seen + i);
        }
    }
    ctx->onset_samples_seen += count;

    // 初回チャンク時にプリバッファ閾値を計算
    if (ctx->prebuf_threshold == 0) {
        // DLS-025: プリバッファを 500ms (8000 samples = 16kHz * 0.5s) に短縮し発話開始を大幅高速化
        // DLS-026 (案A): Vocoder RTF 0.37 の優位性を活かし、プリバッファを 150ms (2400 samples) に短縮
        ctx->prebuf_threshold = std::min<size_t>(total_estimated_samples, 2400);
        ctx->prebuf.reserve(ctx->prebuf_threshold + count);
    }

    if (!ctx->playback_started) {
        // プリバッファ蓄積フェーズ
        ctx->prebuf.insert(ctx->prebuf.end(), samples, samples + count);
        ctx->total_buffered += count;
        if (ctx->total_buffered >= ctx->prebuf_threshold) {
            // プリバッファ到達 -> 再生開始！
            // プリバッファ全量を一度に queue_pcm_to_speaker（isPlaying < 2 でブロッキング）してしまうと
            // 再生消化待ちで Vocoder 生成タスクが停止するため、先頭のリングバッファ分（最大 2 チャンク）のみ
            // まず M5.Speaker に投入し、残りは prebuf に残して逐次生成チャンクと一緒に流す。
            ctx->playback_started = true;
            ctx->t_first_play = (uint32_t)(esp_timer_get_time() / 1000);
            uint32_t delay_ms = ctx->t_first_play - ctx->t_request;
            ESP_LOGI(kTag, "[STREAM] Prebuffer reached (%u samples / %.1f ms audio) -> Playback START (latency=%u ms)",
                     (unsigned)ctx->prebuf.size(), (float)ctx->prebuf.size() * 1000.0f / 16000.0f, (unsigned)delay_ms);
            // DLS-031: 本文プリバッファ到達時刻とフィラー再生終了予定時刻のギャップを計測。
            // 負値 = 本文の準備がフィラー終了より先に間に合っている（望ましい）。
            // 正値 = フィラーが先に鳴り終わり、本文が間に合わず無音が生じている。
            int32_t gap_ms = (int32_t)delay_ms - (int32_t)ctx->filler_end_ms;
            ESP_LOGI(kTag, "[PIPELINE GAP] body ready at %u ms, filler ends at %u ms -> gap=%d ms",
                     (unsigned)delay_ms, (unsigned)ctx->filler_end_ms, (int)gap_ms);
        }
    } else {
        ctx->prebuf.insert(ctx->prebuf.end(), samples, samples + count);
    }

    if (ctx->playback_started && !ctx->prebuf.empty()) {
        // M5.Speaker のキューに空きがあれば prebuf から順次流す（ブロッキングしない）
        while (M5.Speaker.isPlaying(kVoiceChannel) < 2 && !ctx->prebuf.empty()) {
            if (s_abort_requested.load()) return false;
            size_t n = std::min(kChunkSamples, ctx->prebuf.size());
            int16_t *dst = s_pcm_chunk_ring[s_chunk_ring_idx];
            std::memcpy(dst, ctx->prebuf.data(), n * sizeof(int16_t));
            play_voice_pcm(dst, n);
            s_chunk_ring_idx = (s_chunk_ring_idx + 1) % kRingCount;
            ctx->prebuf.erase(ctx->prebuf.begin(), ctx->prebuf.begin() + n);
        }
    }

    return !s_abort_requested.load();
}

// ---- TTS 経路の再生の渡し方。sanoTTS の boards/m5unified/main/nonki_audio_m5.cpp（改名前は saan_audio_m5.cpp）と同じ形 ----
// プリロール 4 チャンク（8,192 sample）を 1 回の playRaw、以後は pull 1 回分（2,048 sample）を
// 1 回の playRaw（リング 3 本。playRaw はキューが満杯ならブロックする）。isPlaying での先行制限はしない。
constexpr size_t kTtsPullSamples = 2048;
constexpr size_t kTtsPrerollSamples = 8192;
constexpr int kTtsRingN = 3;
#if CONFIG_NK_BOARD_STACKCHAN
// DLS-284（nonkiai-stackchan-dev DLS-085）: 通常の先行は4プル、投入は1プルずつ。StackChan の長い返答は8プル先行、4プルずつ投入する。
// PCM バッファは playRaw が読み切るまで保持する。リングは再生中と待機中に加えて充填用の1本を持つ。
constexpr size_t kTtsLongPacketSamples = 4 * kTtsPullSamples;
constexpr size_t kTtsLongPrerollSamples = 8 * kTtsPullSamples;
constexpr size_t kTtsLongSpeechSamples = 2 * kTtsLongPrerollSamples;
constexpr size_t kTtsMaxPacketSamples = kTtsLongPacketSamples;
constexpr size_t kTtsMaxPrerollSamples = kTtsLongPrerollSamples;
#endif
static int16_t *s_nk_pre = nullptr;
static int16_t *s_nk_ring[kTtsRingN];
static size_t s_nk_ridx = 0;
static size_t s_nk_fill = 0;
static bool s_nk_in_preroll = true;

// シリアルの `say` の計測（DLS-159）。nk_voice タスクだけが触る。
//   アンダーラン = 2 回目以降の PCM を M5.Speaker に渡す時点で、スピーカーのキューが空（isPlaying == 0）だった回数
//   （= 再生が合成に追いついて音が途切れた）。区間の境目（nk_boundary_cb）の次の 1 回は、文の間の無音を入れる
//   設計なので数えない。末尾の flush は数えない。
//   鳴らし始め = 要求（voice_player_say_diag を呼んだ時刻）から、最初の PCM を M5.Speaker に渡した時刻まで。
static bool s_diag_on = false;
static bool s_diag_skip = false;
static int s_diag_underruns = 0;
static int64_t s_diag_first_us = 0;

#if CONFIG_NK_BOARD_STACKCHAN
// DLS-093: 字幕。区間（1 回で合成する文なら文全体）の頭の音をスピーカーへ渡すときに、その音が鳴り始める時刻と区間の長さを知らせる。
// 区間の頭（発話の最初の chunk・境目）で長さを預け、最初に渡すときに鳴り始めの時刻（それまでに渡した音の鳴り終わり）を決める。
static uint32_t s_sub_seg_pending = 0;
static void sub_segment_start() {
    if (s_sub_seg_pending == 0) return;
    const int64_t now = esp_timer_get_time();
    nk_subtitle_segment(std::max(now, s_nk_play_end_us), static_cast<int64_t>(s_sub_seg_pending) * 1000000 / kTtsSampleRate);
    s_sub_seg_pending = 0;
}
#endif

static bool nk_stream_consumer_cb(const int16_t *samples, size_t count,
                                  size_t total_estimated_samples, void *user_ctx) {
    auto *ctx = static_cast<HtsPlayStreamCtx *>(user_ctx);
    if (s_abort_requested.load()) return false;
    if (s_nk_pre == nullptr) {
#if CONFIG_NK_BOARD_STACKCHAN
        s_nk_pre = static_cast<int16_t *>(heap_caps_malloc(kTtsMaxPrerollSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        for (int i = 0; i < kTtsRingN; ++i)
            s_nk_ring[i] = static_cast<int16_t *>(heap_caps_malloc(kTtsMaxPacketSamples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#else
        s_nk_pre = static_cast<int16_t *>(heap_caps_malloc(kTtsPrerollSamples * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        for (int i = 0; i < kTtsRingN; ++i)
            s_nk_ring[i] = static_cast<int16_t *>(heap_caps_malloc(kTtsPullSamples * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#endif
        if (!s_nk_pre || !s_nk_ring[0] || !s_nk_ring[1] || !s_nk_ring[2]) {
            ESP_LOGE(kTag, "TTS 再生バッファの確保に失敗");
            // 次の発話で確保し直せるように、確保できた分も返して全部 nullptr に戻す
            heap_caps_free(s_nk_pre);
            s_nk_pre = nullptr;
            for (int i = 0; i < kTtsRingN; ++i) {
                heap_caps_free(s_nk_ring[i]);
                s_nk_ring[i] = nullptr;
            }
            return false;
        }
    }
#if CONFIG_NK_BOARD_STACKCHAN
    if (ctx->total_buffered == 0) {
        s_nk_fill = 0;
        s_nk_in_preroll = true;
        s_sub_seg_pending = nk_tts_segment_samples();   // DLS-093: 最初の区間（文全体）の長さ
        // 分割する長い返事は total_estimated_samples が SIZE_MAX（全体の長さが未定）なので、長い返事として扱う。
        // 全区間を PSRAM にためてから鳴らす作り（DLS-056）はやめ、合成しながら流す（DLS-085。RTF が 1 を下回った）。
        ctx->long_preroll = ctx->conversation && total_estimated_samples >= kTtsLongSpeechSamples;
    }
    size_t prefill = kTtsPrerollSamples;
    size_t packet = kTtsPullSamples;
    if (ctx->long_preroll) {
        prefill = kTtsLongPrerollSamples;
        packet = kTtsLongPacketSamples;
    }
    while (count != 0) {
        const size_t limit = s_nk_in_preroll ? prefill : packet;
        int16_t *dst = s_nk_in_preroll ? s_nk_pre : s_nk_ring[s_nk_ridx];
        const size_t n = std::min(count, limit - s_nk_fill);
        std::memcpy(dst + s_nk_fill, samples, n * sizeof(int16_t));
        samples += n;
        count -= n;
        s_nk_fill += n;
        ctx->total_buffered += n;
        if (s_nk_fill < limit && ctx->total_buffered < total_estimated_samples) continue;

        if (s_diag_on) {
            if (!s_nk_in_preroll) {
                if (s_diag_skip) s_diag_skip = false;
                else if (M5.Speaker.isPlaying(kVoiceChannel) == 0) ++s_diag_underruns;
            }
            if (s_diag_first_us == 0) s_diag_first_us = esp_timer_get_time();
        }
        if (ctx->underruns && !s_nk_in_preroll && !M5.Speaker.isPlaying(kVoiceChannel)) ++*ctx->underruns;
        sub_segment_start();
        const bool accepted = play_voice_pcm(dst, s_nk_fill);
        if (s_nk_in_preroll) s_nk_in_preroll = false;
        else s_nk_ridx = (s_nk_ridx + 1) % kTtsRingN;
        s_nk_fill = 0;
        if (!accepted || s_abort_requested.load()) return false;
    }
    return !s_abort_requested.load();
}
#else
    size_t seen = ctx->total_buffered;
    if (seen == 0) { s_nk_fill = 0; s_nk_in_preroll = true; }
    int16_t *dst = s_nk_in_preroll ? s_nk_pre : s_nk_ring[s_nk_ridx];
    std::memcpy(dst + s_nk_fill, samples, count * sizeof(int16_t));
    s_nk_fill += count;
    seen += count;
    ctx->total_buffered = seen;
    const size_t limit = s_nk_in_preroll ? kTtsPrerollSamples : kTtsPullSamples;
    if (s_nk_fill >= limit || seen >= total_estimated_samples) {
        if (s_diag_on) {
            if (!s_nk_in_preroll) {
                if (s_diag_skip) s_diag_skip = false;
                else if (M5.Speaker.isPlaying(kVoiceChannel) == 0) ++s_diag_underruns;
            }
            if (s_diag_first_us == 0) s_diag_first_us = esp_timer_get_time();
        }
        play_voice_pcm(dst, s_nk_fill);
        if (s_nk_in_preroll) s_nk_in_preroll = false;
        else s_nk_ridx = (s_nk_ridx + 1) % kTtsRingN;
        s_nk_fill = 0;
    }
    return !s_abort_requested.load();
}
#endif


// 半端にたまっている分を送る（合成の最後・区間の境目）
static void nk_consumer_flush() {
    if (s_nk_fill == 0) return;
#if CONFIG_NK_BOARD_STACKCHAN
    if (s_abort_requested.load()) {
        s_nk_fill = 0;
        return;
    }
#endif
    int16_t *src = s_nk_in_preroll ? s_nk_pre : s_nk_ring[s_nk_ridx];
    if (s_diag_on && s_diag_first_us == 0) s_diag_first_us = esp_timer_get_time();
#if CONFIG_NK_BOARD_STACKCHAN
    sub_segment_start();
#endif
    play_voice_pcm(src, s_nk_fill);
    if (s_nk_in_preroll) s_nk_in_preroll = false;
    else s_nk_ridx = (s_nk_ridx + 1) % kTtsRingN;
    s_nk_fill = 0;
}

// 2 つ目以降の区間: 最初の pull が済んだ後に呼ばれる。文の間を 0.5 s に揃える無音を入れる。
// 無音の総量 = 目標 − すでに空いた時間（スピーカーが空だった分）− 前の区間の末尾の無音 − 次の区間の先頭の無音
constexpr int64_t kTtsSentenceGapUs = 500000;
static int16_t *s_nk_zero = nullptr;
static void nk_boundary_cb(void *) {
    if (s_diag_on) s_diag_skip = true;
    nk_consumer_flush();
#if CONFIG_NK_BOARD_STACKCHAN
    s_sub_seg_pending = nk_tts_segment_samples();   // DLS-093: 次の区間（文）の長さ。鳴り始めの時刻は、下の間の無音の後に最初の音を渡すときに決まる
#endif
    const nk_boundary_info_t bi = nk_boundary_info();
    const int64_t now = esp_timer_get_time();
    const int64_t idle_us = now > s_nk_play_end_us ? now - s_nk_play_end_us : 0;
    const int64_t remain_us = s_nk_play_end_us > now ? s_nk_play_end_us - now : 0;
    const int64_t pcm_us = (static_cast<int64_t>(bi.tail_samples) + bi.lead_samples) * 1000000 / kTtsSampleRate;
    int64_t add_us = kTtsSentenceGapUs - idle_us - pcm_us;
    if (add_us < 0) add_us = 0;
    size_t add = static_cast<size_t>(add_us * kTtsSampleRate / 1000000);
    ESP_LOGI(kTag, "[TTS GAP] 前の音の残り %lld ms / すでに空いた %lld ms / PCM の末尾+先頭の無音 %lld ms (tail %d, lead %d sample) -> 無音を %u sample (%lld ms) 足す",
             (long long)(remain_us / 1000), (long long)(idle_us / 1000), (long long)(pcm_us / 1000),
             (int)bi.tail_samples, (int)bi.lead_samples, (unsigned)add, (long long)add_us / 1000);
    if (!s_nk_zero) {
        s_nk_zero = static_cast<int16_t *>(heap_caps_calloc(kTtsPullSamples, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!s_nk_zero) return;
    }
    while (add > 0 && !s_abort_requested.load()) {
        const size_t n = std::min(add, kTtsPullSamples);
        play_voice_pcm_silence(s_nk_zero, n);
        add -= n;
    }
}

#if CONFIG_NK_BOARD_STACKCHAN
static void nk_split_filler(void *user);   // 下の TtsFiller の後に置く（DLS-087）

static esp_err_t nk_synthesize_conversation(const char *text, HtsPlayStreamCtx &ctx) {
    ctx.conversation = true;
    const int64_t started = esp_timer_get_time();
    const bool report = !s_diag_on;
    if (report) {
        s_diag_on = true;
        s_diag_skip = false;
        s_diag_underruns = 0;
        s_diag_first_us = 0;
    }
    // 区間の境目は nk_boundary_cb（文の間を 0.5 s に揃える無音。境目で合成を待った時間もこの 0.5 s に含める）
    nk_tts_set_split_cb(nk_split_filler);
    esp_err_t result = nk_tts_synthesize_text_stream(text, nk_stream_consumer_cb, &ctx);
    nk_tts_set_split_cb(nullptr);
    ctx.conversation = false;
    const nk_utt_stats_t stats = nk_tts_last_stats();
    const size_t prefill = ctx.long_preroll ? kTtsLongPrerollSamples : kTtsPrerollSamples;
    const size_t packet = ctx.long_preroll ? kTtsLongPacketSamples : kTtsPullSamples;
    nk_consumer_flush();
    ESP_LOGI(kTag, "[TTS PLAYBACK] preroll=%u packet=%u underruns=%d samples=%u segments=%u "
             "steady_us=%u budget_us=%u onset_ms=%d result=%s",
             (unsigned)prefill, (unsigned)packet, s_diag_underruns, (unsigned)stats.samples, (unsigned)stats.segments,
             (unsigned)stats.full_med_us, (unsigned)stats.chunk_us,
             s_diag_first_us >= started ? (int)((s_diag_first_us - started) / 1000) : -1,
             esp_err_to_name(result));
    if (report) s_diag_on = false;
    return result;
}
#endif

// ---- 起動時に TTS でフィラーを合成して PSRAM にためる（22,050 Hz int16。末尾に kFillerPauseMs の無音を含む）----
struct TtsFiller { const int16_t *pcm; size_t n; };   // 永続の PCM。書き換えない（DSP は作業領域へ写して通す）
static TtsFiller s_nk_fillers[9];   // 0..7 = kFillerTable、8 = trivia_intro（kTriviaPrefix、英語の声は kTriviaIntroEn）
static const char kTriviaIntroPath[] = "/filler/trivia_intro.wav";
static const TtsFiller *nk_filler_find(const char *wav_path) {
    if (wav_path == nullptr) return nullptr;
    for (size_t i = 0; i < kFillerTableCount && i < 8; ++i)
        if (std::strcmp(kFillerTable[i].wav_path, wav_path) == 0) return s_nk_fillers[i].pcm ? &s_nk_fillers[i] : nullptr;
    if (std::strcmp(kTriviaIntroPath, wav_path) == 0) return s_nk_fillers[8].pcm ? &s_nk_fillers[8] : nullptr;
    return nullptr;
}
#if CONFIG_NK_BOARD_STACKCHAN

// 分割する長い返事（天気など）の頭に、考えている相づちを 1 つ鳴らす（ユーザー指定。DLS-087）。
// 1 文目を先読みして鳴らし始めるまでの約 1.8 秒を埋める。フィラーを鳴らし済みの経路（lead_filler）では鳴らさない。
static void nk_split_filler(void *user) {
    nk_subtitle_split();   // DLS-093: 字幕を文ごとにする（区間の頭の音を渡すたびに sub_segment_start が次の文の時刻と長さを知らせる）
    auto *ctx = static_cast<HtsPlayStreamCtx *>(user);
    if (ctx->lead_filler || s_abort_requested.load()) return;
    if (nk_tts_split_by_command()) return;   // DLS-332: 発話時コマンド `###` で分けた文は長い返事ではない。相づちを鳴らさない
    static const struct { const char *text, *wav; } kLead[] = {
        {"えーっと", "/filler/eetto.wav"}, {"えっとね", "/filler/ettone.wav"}, {"うーんと", "/filler/uunto.wav"}};
    const auto &lf = kLead[esp_random() % (sizeof kLead / sizeof kLead[0])];
    const TtsFiller *sf = nk_filler_find(lf.wav);
    const bool queued = sf != nullptr && play_voice_pcm_shared(sf->pcm, sf->n);
    ctx->lead_filler = queued;
    ESP_LOGI(kTag, "[SPLIT FILLER] 分割する返事の頭に '%s' を鳴らす: %s", lf.text, queued ? "鳴らした" : "鳴らせなかった");
}
#endif

// DLS-221: フィラーを DSP に通して渡すときの作業領域（PSRAM）。最長のフィラー 1 本分を最初に使うときに 1 回だけ取る。
static int16_t *dsp_scratch(size_t count) {
    if (s_dsp_scratch == nullptr) {
        size_t cap = 0;
        for (const auto &f : s_nk_fillers)
            if (f.pcm != nullptr) cap = std::max(cap, f.n);
        if (cap == 0) return nullptr;
        s_dsp_scratch = static_cast<int16_t *>(heap_caps_malloc(cap * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (s_dsp_scratch == nullptr) return nullptr;
        s_dsp_scratch_cap = cap;
        ESP_LOGI(kTag, "[DSP] フィラーの作業領域を確保: %u 標本（%u B、PSRAM）", (unsigned)cap, (unsigned)(cap * sizeof(int16_t)));
    }
    return count <= s_dsp_scratch_cap ? s_dsp_scratch : nullptr;
}
struct PreloadCtx { int16_t *buf; size_t n, cap; };
static bool nk_preload_cb(const int16_t *s, size_t cnt, size_t total, void *u) {
    auto *c = static_cast<PreloadCtx *>(u);
    if (total == static_cast<size_t>(-1)) return false;   // 分割された = 想定外
    const size_t pause = static_cast<size_t>(kTtsSampleRate) * kFillerPauseMs / 1000;
    if (!c->buf) {
        c->cap = total + pause;
        c->buf = static_cast<int16_t *>(heap_caps_calloc(c->cap, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!c->buf) return false;
    }
    if (c->n + cnt > c->cap) return false;
    std::memcpy(c->buf + c->n, s, cnt * sizeof(int16_t));
    c->n += cnt;
    return true;
}
static void show_boot_voice_name() {
    char label[40];
    const char *name = nk_tts_model_name();
    const char *sha8 = nk_tts_model_sha8();
    snprintf(label, sizeof label, "voice: %s%s", name ? "" : (sha8 ? "#" : ""),
             name ? name : (sha8 ? sha8 : "?"));
    nk_boot_voice_name(label);
}
static void nk_fillers_preload() {
    const size_t psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const size_t int_before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const int64_t t0 = esp_timer_get_time();
    size_t bytes = 0;
    // プログレスバー用: 各フィラーの合成時間の見込み（ms。実測の比）と累計
    static const int kExpectMs[9] = {630, 633, 579, 564, 563, 506, 506, 561, 1226};
    int cum_ms = 0;
    const bool en = nk_tts_lang_en();
    for (int i = 0; i < 9; ++i) {
        // DLS-313: 豆知識の前置きは声の言語のもの（英語は本文の前の空白を除いた文）
        const char *text = i < 8 ? nk_phrase_filler(i) : (en ? kTriviaIntroEn : kTriviaPrefix);
        PreloadCtx c{nullptr, 0, 0};
        const int64_t t1 = esp_timer_get_time();
        const esp_err_t err = nk_tts_synthesize_text_stream(text, nk_preload_cb, &c);
        const double ms = (double)(esp_timer_get_time() - t1) / 1000.0;
        cum_ms += kExpectMs[i];
        {
            char lb[24];
            snprintf(lb, sizeof lb, "FILLER %d/9", i + 1);
            nk_boot_progress(lb, 19 + 81 * cum_ms / (5768 + 1900));    // 1900 = 後に続く「3、2、1。」の合成の見込み（sing32 DLS-017）
        }
        if (err == ESP_OK && c.buf) {
            s_nk_fillers[i] = {c.buf, c.cap};
            bytes += c.cap * sizeof(int16_t);
            ESP_LOGI(kTag, "[FILLER PRELOAD] %d '%s': 合成 %.1f ms / 音声 %.3f s + 間 %u ms = %u sample (%u B)", i, text, ms,
                     (double)c.n / kTtsSampleRate, (unsigned)kFillerPauseMs, (unsigned)c.cap, (unsigned)(c.cap * 2));
        } else {
            ESP_LOGE(kTag, "[FILLER PRELOAD] %d '%s' の合成に失敗 (%s)", i, text, esp_err_to_name(err));
            if (c.buf) heap_caps_free(c.buf);
        }
    }
    ESP_LOGI(kTag, "[FILLER PRELOAD] 9 本の合成の合計 %.1f ms / PSRAM 使用 %u B（free %u -> %u）/ 内部 DRAM free %u -> %u",
             (double)(esp_timer_get_time() - t0) / 1000.0, (unsigned)bytes, (unsigned)psram_before,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)int_before,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}
// DLS-234: WAV 連結の予備は無い（LittleFS を無くした。DLS-194 から LittleFS の中身は空で、予備は今も開けずに終わっていた）。
// 声（TTS）が使えないとき、発話は飛ばして理由を 1 行出す。呼び出し側（play_phrase の最後・量子化テストの合成失敗・BLE の 0x16「WAV 連結のみ」）の
// 流れと返す値は今までどおり（WAV を 1 つも鳴らさずに終わる）。終端のゼロフラッシュも今までどおり。
static void play_phrase_wav_fallback(const char *text) {
    ESP_LOGW(kTag, "WAV の予備は無い。声（TTS）が使えないので発話を飛ばす: '%s'", text);
    flush_silence_and_wait();
}

// P7-3: 相づち・フィラー辞書検索
const char *nk_find_filler_wav(const char *text) {
    if (text == nullptr || *text == '\0') return nullptr;
    // 1. 完全一致
    for (size_t i = 0; i < kFillerTableCount; ++i) {
        if (std::strcmp(text, nk_phrase_filler(i)) == 0) {
            return kFillerTable[i].wav_path;
        }
    }
    // 2. 句読点（、。）等を除去した完全一致
    char clean_text[64];
    size_t d = 0;
    for (size_t s = 0; text[s] != '\0' && d < sizeof(clean_text) - 1; ++s) {
        if ((uint8_t)text[s] == 0xE3 && (uint8_t)text[s+1] == 0x80 && 
            ((uint8_t)text[s+2] == 0x81 || (uint8_t)text[s+2] == 0x82)) { // 「、」または「。」
            s += 2;
            continue;
        }
        if (text[s] == ',' || text[s] == '.' || text[s] == '!' || text[s] == '?') continue;
        clean_text[d++] = text[s];
    }
    clean_text[d] = '\0';
    if (d > 0 && std::strcmp(clean_text, text) != 0) {
        for (size_t i = 0; i < kFillerTableCount; ++i) {
            if (std::strcmp(clean_text, nk_phrase_filler(i)) == 0) {
                return kFillerTable[i].wav_path;
            }
        }
    }
    return nullptr;
}

// `say` の 1 発話ぶんのログを 1 行出す（合成が終わった直後。再生の終わりは待たない）。
static void log_say_report(const char *text, bool completed, int64_t t_req_us) {
    const nk_utt_stats_t st = nk_tts_last_stats();
    static const char *const kRoute[] = {"かな", "辞書", "拒否"};
    nk::SayReport r;
    r.text = text;
    r.route = (st.route >= 0 && st.route <= 2) ? kRoute[st.route] : "不明";
    r.g2p_status = st.g2p_status ? st.g2p_status_text : "OK";
    r.ids = st.ids; r.segments = st.segments;
    r.g2p_ms = st.g2p_us / 1000.0; r.init_ms = st.init_us / 1000.0; r.pull_ms = st.pull_us / 1000.0;
    r.audio_s = (double)st.samples / kTtsSampleRate;
    r.pulls = st.pulls; r.full_pulls = st.full_pulls; r.over_budget = st.over_budget;
    r.full_med_ms = st.full_med_us / 1000.0; r.full_mean_ms = st.full_mean_us / 1000.0; r.chunk_ms = st.chunk_us / 1000.0;
    r.underruns = s_diag_underruns;
    r.start_ms = s_diag_first_us ? (double)(s_diag_first_us - t_req_us) / 1000.0 : -1;
    r.completed = completed;
    char line[640];
    nk::format_say_log(line, sizeof line, r);
    ESP_LOGI(kTag, "%s", line);
    if (st.pull_logged >= 256) ESP_LOGW(kTag, "[SAY] pull が 256 回を超えたため、定常 xRT は最初の 256 回の満チャンクだけの値");
}

bool play_phrase(const char *text, bool exact = false, bool diag = false, bool verbose = false, int64_t t_req_us = 0) {
    const int64_t t_play_phrase_us = esp_timer_get_time();
    if (text == nullptr || *text == '\0') return false;
#if CONFIG_NK_BOARD_STACKCHAN
    struct SpeechEventDone {
        bool active = false;
        void start(const char *body) {
            if (!active) {
                active = true;
                nk::Event("speech").text("phase", "start").text("text", body).emit();
                nk_subtitle_begin(body);   // DLS-093: 字幕
            }
        }
        ~SpeechEventDone() {
            if (active) { nk::Event("speech").text("phase", "done").emit(); nk_subtitle_end(); }
        }
    } speech_event;
#else
    struct SpeechEventDone {
        bool active = false;
        void start(const char *body) {
            if (!active) { active = true; nk::Event("speech").text("phase", "start").text("text", body).emit(); }
        }
        ~SpeechEventDone() { if (active) nk::Event("speech").text("phase", "done").emit(); }
    } speech_event;
#endif
    // DLS-313: 豆知識の前置き（日本語か英語）。前置きは起動時に合成した 8 番を鳴らし、本文だけを合成する
    // 起動時にためた前置きは声の言語のものなので、声と違う言語の前置きで始まる文は豆知識として扱わない（そのまま合成する）
    const char *const trivia_found = nk_trivia_prefix_of(text);
    const char *const trivia_prefix = trivia_found != nullptr && (trivia_found == kTriviaPrefixEn) == nk_tts_lang_en() ? trivia_found : nullptr;
    const bool trivia = trivia_prefix != nullptr;
    s_playing.store(true);
    s_abort_requested.store(false);

    // DLS-024: 発話中のセンサーサスペンド（音声全集中・Core 1 開放）
    nk_imu_suspend();
    // DLS-221: 声の EQ・リミッタの設定は発話の頭のここで取り込む（ES8311 の I2C は IMU が idle になってから触る）。
    dsp_begin_utterance();
    struct DspUtteranceLog { ~DspUtteranceLog() { dsp_log_utterance(); } } dsp_utterance_log;

    // P7-3: 単体相づち・フィラーキャッシュ（4-bit IMA-ADPCM）に完全一致するか判定
    // diag（シリアルの say）は合成の速さを測るので、フィラーの完全一致で合成を飛ばさない
    const char *filler_wav = diag ? nullptr : nk_find_filler_wav(text);
    if (filler_wav != nullptr) {
        speech_event.start(text);
        ESP_LOGI(kTag, "[FILLER EXACT HIT] '%s' -> %s (Zero-latency direct playback)", text, filler_wav);
        // TTS: 起動時に合成して PSRAM にためた PCM を鳴らす（WAV は使わない）
        const TtsFiller *hit = nk_filler_find(filler_wav);
        esp_err_t err = ESP_ERR_NOT_FOUND;
        if (hit != nullptr) {
            const int64_t t_hit = esp_timer_get_time();
            err = play_voice_pcm_shared(hit->pcm, hit->n) ? ESP_OK : ESP_FAIL;
            ESP_LOGI(kTag, "[FILLER] 完全一致の再生: 要求から playRaw まで %lld us / 長さ %u sample (%.0f ms, 間を含む)",
                     (long long)(t_hit - t_play_phrase_us), (unsigned)hit->n, hit->n * 1000.0 / kTtsSampleRate);
        }
        if (err == ESP_OK) {
            flush_silence_and_wait();
            nk_imu_resume();
            s_playing.store(false);
            return !s_abort_requested.load();
        }
        ESP_LOGW(kTag, "完全一致のフィラー '%s' を鳴らせなかった: %s。合成に進む", filler_wav, esp_err_to_name(err));
    }

    // P7-6 / DLS-031: 並行合成パイプライン (フィラー先行再生 + HTS バックグラウンド並行合成)
    // DLS-031: フィラーを 512 サンプルのチャンクへ分割して 2 スロットキューイングに乗せると、
    // front/state/MLPG 実行中は誰もチャンクを補充できずぶつ切れになる（棄却済み仮説）。
    // 代わりにフィラー(+無音)を 1 回の playRaw でまとめて投入し、M5.Speaker のスロット1つを
    // 占有させたまま最後まで途切れず鳴らし切る。本文は stream_ctx.prebuf（スロット2）側で
    // 既存ロジックのままプリバッファ・逐次キューイングする。
    if (!exact && nk_tts_is_ready() && kFillerTableCount > 0) {
        uint32_t t_req = (uint32_t)(esp_timer_get_time() / 1000);
        const size_t f_index = esp_random() % kFillerTableCount;
        const char *const f_text = trivia ? trivia_prefix : nk_phrase_filler(f_index);
        const char *const f_path = trivia ? "/filler/trivia_intro.wav" : kFillerTable[f_index].wav_path;

        // フィラー PCM は M5.Speaker が実際に読み終える（または stop() で参照を断つ）まで
        // 生存させる必要がある。M5.Speaker.playRaw() はデータをコピーせず、再生タスクが
        // 後からこのポインタを直接読むため、このブロックのスコープを抜けて filler_pcm が
        // 破棄される前に、必ずどちらかの状態を保証する（正常終了/abort/合成失敗の全出口）。
        // TTS のフィラー PCM は起動時に PSRAM へ合成済み（永続。playRaw が後から読むので解放しない）
        bool filler_queued = false;
        uint32_t filler_end_ms = 0;
        int64_t filler_dur_us = 0;

        const TtsFiller *sf = nk_filler_find(f_path);
        if (sf != nullptr) {
            const float filler_total_ms = (float)sf->n * 1000.0f / (float)kTtsSampleRate;
            filler_dur_us = static_cast<int64_t>(sf->n) * 1000000 / kTtsSampleRate;

            // 分割せず 1 回の playRaw でまとめて投入（ぶつ切れ防止の本体）。
            filler_queued = play_voice_pcm_shared(sf->pcm, sf->n);
            // Remove the prefix only after its audio was successfully queued.
            if (trivia && filler_queued) text += std::strlen(trivia_prefix);

            const uint32_t t_first = (uint32_t)(esp_timer_get_time() / 1000);
            filler_end_ms = filler_queued ? (t_first - t_req) + (uint32_t)(filler_dur_us / 1000) : 0;

            ESP_LOGI(kTag, "[PIPELINE START] Lead filler '%s' (total=%.0f ms incl. %ums pause, single playRaw, "
                     "22050 Hz) -> queued=%u (latency=%u ms)",
                     f_text, filler_total_ms, (unsigned)kFillerPauseMs,
                     (unsigned)filler_queued, (unsigned)(t_first - t_req));
        } else {
            ESP_LOGW(kTag, "TTS filler が無い (%s)、フィラー無しで続ける", f_path);
        }

        // 本文用のストリームコンテキストは新規に作る（playback_started=false からの
        // 既存プリバッファロジックそのまま）。filler_end_ms のみギャップ計測用に渡す。
        HtsPlayStreamCtx stream_ctx;
        stream_ctx.t_request = t_req;
        stream_ctx.filler_end_ms = filler_end_ms;
#if CONFIG_NK_BOARD_STACKCHAN
        stream_ctx.lead_filler = filler_queued;
#endif

        // フィラーが再生されている「裏」で、直ちに本文の HTS 音声合成を開始！
        speech_event.start(text);
        ESP_LOGI(kTag, "[PIPELINE SYNTH] Starting concurrent HTS synth for body: '%s'...", text);
#if CONFIG_NK_BOARD_STACKCHAN
        esp_err_t err = nk_synthesize_conversation(text, stream_ctx);
#else
        esp_err_t err = nk_tts_synthesize_text_stream(text, nk_stream_consumer_cb, &stream_ctx);
        nk_consumer_flush();
#endif
        uint32_t t_synth_done = (uint32_t)(esp_timer_get_time() / 1000);
        ESP_LOGI(kTag, "[PIPELINE SYNTH DONE] Body synth finished in %u ms (total from request: %u ms)",
                 (unsigned)(t_synth_done - stream_ctx.t_request), (unsigned)(t_synth_done - t_req));
        // DLS-033 (診断ログ): 末尾無音 = 本文の総サンプル数から最後に |x|>500 だった位置を引いた
        // 残り。本文全体は保持していないので、コールバックが記録した通し番号だけで計算する。
        if (stream_ctx.onset_samples_seen > 0) {
            const int64_t tail_samples = stream_ctx.last_loud_sample_index >= 0
                ? (int64_t)stream_ctx.onset_samples_seen - stream_ctx.last_loud_sample_index - 1
                : (int64_t)stream_ctx.onset_samples_seen;
            const float tail_ms = (float)tail_samples * 1000.0f / (float)kExpectedSampleRate;
            ESP_LOGI(kTag, "[BODY TAIL SILENCE] %lld samples (%.1f ms) after last |x|>500 (body total %u samples)",
                     (long long)tail_samples, tail_ms, (unsigned)stream_ctx.onset_samples_seen);
        }

        if (err == ESP_OK) {
            // 合成完了後、キューに残っている全サンプルを M5.Speaker に流し切る
            if (!stream_ctx.prebuf.empty() && !s_abort_requested.load()) {
                queue_pcm_to_speaker(stream_ctx.prebuf.data(), stream_ctx.prebuf.size());
                stream_ctx.prebuf.clear();
            }
            // flush_silence_and_wait() は isPlaying(kVoiceChannel) が 0 になるまで待つ
            // （abort 時は待たずに戻るが、その場合は abort 元が既に stop() 済み）。
            // ここまで来ればフィラー分も含めて再生が完全に終わっているか停止済みなので、
            // この直後に filler_pcm がスコープを抜けて破棄されても安全。
            flush_silence_and_wait();
            nk_imu_resume();
            s_playing.store(false);
            return !s_abort_requested.load();
        }
        ESP_LOGW(kTag, "Concurrent HTS stream synth failed (%s), falling back", esp_err_to_name(err));
        // 合成失敗（abort 含む）でこのブロックを抜ける経路: フィラーがまだ再生中の可能性が
        // あるため、filler_pcm を破棄する前に明示的に stop してポインタ参照を断つ。
        // abort 経路は voice_player_say()/voice_player_stop() が既に
        // M5.Speaker.stop(kVoiceChannel) 済みだが、非 abort の合成失敗ではまだ止めていないので
        // ここで必ず止める（同チャンネルへの stop() の重複呼び出しは無害）。
        if (filler_queued) {
            M5.Speaker.stop(kVoiceChannel);
        }
        if (s_abort_requested.load()) {
            nk_imu_resume();
            s_playing.store(false);
            return !s_abort_requested.load();
        }
        // filler_pcm はこの直後にブロックスコープを抜けて破棄されるが、上記 stop() により安全。
    }

    // TTS 経路: exact でも文を区切らず全体を 1 回で合成する（nk_tts が 1 回で合成できる上限を超えるときだけ、文末（。！？）で
    // 分割し、区間の間は 0.5 s の無音を入れる）。
    if (exact) {
        bool completed = nk_tts_is_ready();
        if (completed) {
            HtsPlayStreamCtx stream_ctx;
            stream_ctx.t_request = (uint32_t)(esp_timer_get_time() / 1000);
            speech_event.start(text);
            ESP_LOGI(kTag, "[EXACT SYNTH] '%s'", text);
            if (diag) {
                s_diag_on = true; s_diag_skip = false; s_diag_underruns = 0; s_diag_first_us = 0;
                nk_tts_set_verbose(verbose);
            }
#if CONFIG_NK_BOARD_STACKCHAN
            const esp_err_t err = nk_synthesize_conversation(text, stream_ctx);
#else
            const esp_err_t err = nk_tts_synthesize_text_stream(text, nk_stream_consumer_cb, &stream_ctx);
            nk_consumer_flush();
#endif
            completed = err == ESP_OK && !s_abort_requested.load();
            if (diag) {
                log_say_report(text, completed, t_req_us);
                s_diag_on = false;
                nk_tts_set_verbose(false);
            }
            if (completed) flush_silence_and_wait();
            else ESP_LOGW(kTag, "[EXACT SYNTH FAILED] %s", esp_err_to_name(err));
        }
        completed = completed && !s_abort_requested.load();
        if (!completed) M5.Speaker.stop(kVoiceChannel);
        ESP_LOGI(kTag, "[EXACT FINISHED] completed=%d", (int)completed);
        nk_imu_resume();
        s_playing.store(false);
        return completed;
    }

    // 2. HTS が初期化されていない場合のフォールバック (従来動作)
    speech_event.start(text);
    if (nk_tts_is_ready()) {
        HtsPlayStreamCtx stream_ctx;
        stream_ctx.t_request = (uint32_t)(esp_timer_get_time() / 1000);
#if CONFIG_NK_BOARD_STACKCHAN
        esp_err_t err = nk_synthesize_conversation(text, stream_ctx);
#else
        esp_err_t err = nk_tts_synthesize_text_stream(text, nk_stream_consumer_cb, &stream_ctx);
        nk_consumer_flush();
#endif
        if (err == ESP_OK) {
            if (!stream_ctx.prebuf.empty() && !s_abort_requested.load()) {
                queue_pcm_to_speaker(stream_ctx.prebuf.data(), stream_ctx.prebuf.size());
                stream_ctx.prebuf.clear();
            }
            flush_silence_and_wait();
            nk_imu_resume();
            s_playing.store(false);
            return !s_abort_requested.load();
        }
    }

    // 2. 声（TTS）が使えない場合: WAV の予備は無い（DLS-234）ので、play_phrase_wav_fallback が理由を出して発話を飛ばす
    if (trivia) {
        // 「知ってる」の漢字を含む導入は、導入だけ別に扱う（本文と分けて 2 回呼ぶ。流れは DLS-194 以降の試験 tools/test_trivia_pipeline.py が見る）。
        if (!s_abort_requested.load()) {
            play_phrase_wav_fallback(trivia_prefix == kTriviaPrefix ? "ねえ、しってる。" : kTriviaIntroEn);
        }
        text += std::strlen(trivia_prefix);
    }
    play_phrase_wav_fallback(text);
    nk_imu_resume();
    s_playing.store(false);
    return !s_abort_requested.load();
}

enum VoiceMsgType {
    VOICE_MSG_SAY = 0,
    VOICE_MSG_SAY_WAV_ONLY,
    VOICE_MSG_TEST_QUANT,
    VOICE_MSG_SING,         // sing32 DLS-010: ためた曲のテキストを歌う（diag = 音を鳴らさない、quant_mode = 移調 + 64）
    VOICE_MSG_STORY,        // DLS-338: 物語を話す（quant_mode = 物語の番号）
};

struct VoiceMessage {
    VoiceMsgType type;
    uint8_t quant_mode;
    uint32_t ticket = 0;
    bool exact = false;
    bool diag = false;      // シリアルの say: フィラーで飛ばさず必ず合成し、計測のログを出す
    bool verbose = false;   // say -v
    int64_t t_req_us = 0;
    char text[NK_VOICE_PLAYER_TEXT_MAX_BYTES + 1];  // DLS-222: 天気の文（最長 381 B）が収まる大きさ（旧 128）
};

// DLS-222: 送り手の作業用の 1 通。VoiceMessage が 400 B を超えたので、BLE の host タスク（スタック 4 KB）や serial_say（6 KB）のような
// 小さいスタックには置かない。音声ロック（VoiceAudioGuard）の中でだけ使い、xQueueSend が複製してから手放す。
VoiceMessage s_send_message;

struct QuantStreamContext {
    uint8_t quant_mode = 0;
    HtsPlayStreamCtx base_ctx;
    // IMA-ADPCM 復号・追跡用状態
    int16_t adpcm_pred = 0;
    int8_t adpcm_idx = 0;
};

static void apply_quantization_to_samples(int16_t *samples, size_t count, uint8_t quant_mode,
                                         int16_t &adpcm_pred, int8_t &adpcm_idx) {
    if (quant_mode == 0) return; // 16-bit PCM: そのまま

    static const int16_t kStepTab[89] = {
        7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
        19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
        50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
        130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
        337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
        876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
        2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
        5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
        15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767
    };
    static const int8_t kIdxTab[16] = {
        -1, -1, -1, -1, 2, 4, 6, 8,
        -1, -1, -1, -1, 2, 4, 6, 8
    };

    if (quant_mode == 1) {
        // 8-bit PCM (下位8bit切り捨て & 8bit量子化ノイズシミュレーション)
        for (size_t i = 0; i < count; ++i) {
            int8_t s8 = (int8_t)(samples[i] >> 8);
            samples[i] = ((int16_t)s8) << 8;
        }
    } else if (quant_mode == 2) {
        // 4-bit IMA-ADPCM (エンコード -> 即時デコード往復シミュレーション)
        for (size_t i = 0; i < count; ++i) {
            int16_t s16 = samples[i];
            int16_t step = kStepTab[adpcm_idx];
            int16_t diff = s16 - adpcm_pred;
            uint8_t sign = 0;
            if (diff < 0) { sign = 8; diff = -diff; }
            uint8_t nibble = 0;
            if (diff >= step) { nibble |= 4; diff -= step; }
            step >>= 1;
            if (diff >= step) { nibble |= 2; diff -= step; }
            step >>= 1;
            if (diff >= step) { nibble |= 1; }
            nibble |= sign;

            // ADPCM デコード
            int16_t step_d = kStepTab[adpcm_idx];
            int16_t diff_d = step_d >> 3;
            if (nibble & 1) diff_d += (step_d >> 2);
            if (nibble & 2) diff_d += (step_d >> 1);
            if (nibble & 4) diff_d += step_d;
            if (nibble & 8) adpcm_pred -= diff_d;
            else adpcm_pred += diff_d;
            adpcm_pred = (int16_t)std::clamp<int32_t>(adpcm_pred, -32768, 32767);
            adpcm_idx = (int8_t)std::clamp<int>(adpcm_idx + kIdxTab[nibble], 0, 88);
            samples[i] = adpcm_pred;
        }
    }
}

static bool hts_stream_quant_consumer_cb(const int16_t *samples, size_t count,
                                         size_t total_estimated_samples, void *user_ctx) {
    auto *qctx = static_cast<QuantStreamContext *>(user_ctx);
    if (s_abort_requested.load()) return false;

    // 量子化変換用の一時バッファにコピーして量子化
    std::vector<int16_t> qbuf(samples, samples + count);
    apply_quantization_to_samples(qbuf.data(), count, qctx->quant_mode,
                                  qctx->adpcm_pred, qctx->adpcm_idx);

    return hts_stream_consumer_cb(qbuf.data(), count, total_estimated_samples, &qctx->base_ctx);
}

static void do_play_test_quant(uint8_t quant_mode, const char *text) {
    s_abort_requested.store(false);
    s_playing.store(true);
    nk_imu_suspend();
    dsp_begin_utterance();

    const char *phrase = (text != nullptr && text[0] != '\0') ? text : "うん、そうだね";
    ESP_LOGI(kTag, "Play test quant: mode=%u text='%s'", (unsigned)quant_mode, phrase);

    if (nk_tts_is_ready()) {
        QuantStreamContext qctx;
        qctx.quant_mode = quant_mode;
        qctx.base_ctx.t_request = (uint32_t)(esp_timer_get_time() / 1000);
        esp_err_t err = nk_tts_synthesize_text_stream(phrase, hts_stream_quant_consumer_cb, &qctx);
        if (err == ESP_OK) {
            if (!qctx.base_ctx.prebuf.empty() && !s_abort_requested.load()) {
                queue_pcm_to_speaker(qctx.base_ctx.prebuf.data(), qctx.base_ctx.prebuf.size());
                qctx.base_ctx.prebuf.clear();
            }
            flush_silence_and_wait();
            nk_imu_resume();
            s_playing.store(false);
            return;
        }
        ESP_LOGW(kTag, "HTS quant test synth failed (%s)", esp_err_to_name(err));
    }

    // 声（TTS）が使えないとき: WAV の予備は無い（DLS-234）ので発話を飛ばす
    play_phrase_wav_fallback(phrase);
    flush_silence_and_wait();
    nk_imu_resume();
    s_playing.store(false);
}

// ---- 歌（sing32 DLS-010）----
constexpr size_t kSongTextBytes = 16384;
char *s_song_text = nullptr;          // PSRAM。最初の song で確保する
size_t s_song_len = 0;

bool sing_should_abort() { return s_abort_requested.load(); }
std::atomic<bool> s_singing(false);      // do_sing の頭（相づち）から歌い終わりまで。画面ボタンと sing stop が見る（sing32 DLS-019）

#if CONFIG_NK_BOARD_STACKCHAN
constexpr char kJinglePrefaceText[] = "ジングルベル。";   // DLS-339: 前置きは曲名だけ（「歌を歌うね」は別に持つ）
struct SingPreface {
    const char *text;
    const int16_t *pcm = nullptr;
    size_t samples = 0;
    int64_t tail_us = 0;
    uint8_t rate = 0;
    double k = 0;
};

static SingPreface s_sing_prefaces[] = {
    {kJinglePrefaceText},
    {"どんぐりころころ。"},
};
// DLS-318: 英語の声の前置き（本体の英語の曲 ID 0・1 の曲名。do_sing の「<曲名>.」と同じ文。DLS-339）。起動時に声の言語で s_sing_prefaces の文を替える
static const char *const kSingPrefaceTextEn[] = {"Jingle Bells.", "Twinkle Twinkle Little Star."};
static_assert(sizeof(kSingPrefaceTextEn) / sizeof(kSingPrefaceTextEn[0]) == sizeof(s_sing_prefaces) / sizeof(s_sing_prefaces[0]), "前置きは日英で同じ数");

static void sing_prepare_preface(SingPreface &preface) {
    const uint8_t rate = nk_tts_get_rate_x100();
    const double k = nk_tts_params().k;
    PreloadCtx pcm{nullptr, 0, 0};
    const esp_err_t err = nk_tts_synthesize_text_stream(preface.text, nk_preload_cb, &pcm);
    if (err == ESP_OK && pcm.n) {
        size_t voiced = pcm.n;
        while (voiced && std::abs(static_cast<int>(pcm.buf[voiced - 1])) <= 500) --voiced;
        if (voiced) {
            const int64_t tail = static_cast<int64_t>(pcm.n - voiced) * 1000000 / kTtsSampleRate;
            preface = {preface.text, pcm.buf, pcm.n, tail, rate, k};
            ESP_LOGI(kTag, "[SING PREFACE] 起動時に確保 samples=%u tail_us=%u title=%s",
                     (unsigned)pcm.n, (unsigned)tail, preface.text);
            return;
        }
    }
    heap_caps_free(pcm.buf);
}
#endif

// 歌の再生（別のタスク）。合成（nk_voice のタスク）が句を足すたびに ready が進み、そこまでを、ふつうの発話と同じ受け口（音量・リミッタ・EQ の鎖）に流す。
struct SingPlay {
    std::atomic<const int16_t *> pcm{nullptr};
    std::atomic<size_t> total{0}, ready{0};
    std::atomic<int64_t> start_at{0};
    std::atomic<bool> finished{false};      // 合成が終わった（成功でも失敗でも）。ready より先はもう増えない
    std::atomic<bool> done{false};          // 再生のタスクが終わった
    int64_t first_us = 0;                   // 最初の音を流した時刻
    int64_t count_us = 0;                   // 「3、2、1。」を流し始めた時刻（言わなければ 0）
    uint32_t wait_ms = 0;                   // 鳴らし始めた後に、合成を待って止まった時間
#if CONFIG_NK_BOARD_STACKCHAN
    int underruns = 0;
    size_t ready_at_count = 0;
    size_t ready_at_start = 0;
    const SingPreface *preface = nullptr;
    int64_t preface_end_us = 0;
    int64_t title_end_us = 0;               // 曲名を合成してから言ったとき、その音の終わり（末尾の無音を含む）
    int64_t title_tail_us = 0;              // その末尾の無音
#endif
    bool ok = true;
};

void sing_ready_cb(void *ctx, const int16_t *pcm, size_t total, size_t ready, int64_t start_at_us) {
    auto *sp = static_cast<SingPlay *>(ctx);
    sp->total.store(total); sp->start_at.store(start_at_us); sp->ready.store(ready); sp->pcm.store(pcm);
}

// 歌い出しの直前に言う「3、2、1。」（sing32 DLS-014）。起動時に 1 回だけ合成して PSRAM に持つ（sing32 DLS-017。歌うときは合成の時間が要らない）。
// 起動時に作れなかったときは、最初に歌うときに作る。
// 文は声の言語で選ぶ（DLS-318。phrase_table.h の nk_phrase_sing_count。日本語「3、2、1。」/ 英語 "Three, two, one."）
constexpr int64_t kSingCountGapUs = 300000;     // 数え終わりから歌い出しまでの間
int16_t *s_sing_count = nullptr;
size_t s_sing_count_n = 0;
#if CONFIG_NK_BOARD_STACKCHAN
int64_t s_sing_count_gap_after_pcm_us = kSingCountGapUs;
int32_t s_sing_count_onset_ms[4] = {};   // 「3」「2」「1」の各発声の頭（カウントの PCM の頭から）。首のうなずきに使う（DLS-083）
int s_sing_count_onsets = 0;

// 10 ms ごとの平均振幅が口の開きと同じ 500 以上を声とし、80 ms 以上の無音の後の声の頭を数字の頭とする。
// 「いち」は「い」と「ち」の間でも切れるので、数字の数（3）で打ち切る。
static void sing_count_find_onsets(const int16_t *pcm, size_t n) {
    constexpr size_t kWin = kTtsSampleRate / 100;
    constexpr int kGapWins = 8;
    constexpr int kDigits = 3;
    s_sing_count_onsets = 0;
    int silent = kGapWins;
    for (size_t off = 0; off + kWin <= n && s_sing_count_onsets < kDigits; off += kWin) {
        uint32_t sum = 0;
        for (size_t i = 0; i < kWin; ++i) sum += static_cast<uint32_t>(std::abs(static_cast<int>(pcm[off + i])));
        if (sum / kWin >= 500) {
            if (silent >= kGapWins) s_sing_count_onset_ms[s_sing_count_onsets++] = static_cast<int32_t>(off * 1000 / kTtsSampleRate);
            silent = 0;
        } else {
            ++silent;
        }
    }
}
#endif

// DLS-339: 歌の前置きの頭「歌を歌うね。」（英語 "Let's sing a song."）。カウントと同じく起動時に 1 回合成して持ち、すぐ鳴らす（前の相づちの代わり）。
// 起動時に作れなかったときは、最初に歌うときに作る。曲名の前に kSingIntroGapUs の間をおく。
constexpr int64_t kSingIntroGapUs = 800000;
int16_t *s_sing_intro = nullptr;
size_t s_sing_intro_n = 0;
void sing_intro_prepare(const char *when) {
    if (s_sing_intro) return;
    PreloadCtx c{nullptr, 0, 0};
    const char *const text = nk_phrase_sing_intro();
    const esp_err_t err = nk_tts_synthesize_text_stream(text, nk_preload_cb, &c);
    if (err == ESP_OK && c.buf && c.n) { s_sing_intro = c.buf; s_sing_intro_n = c.n; }
    else if (c.buf) heap_caps_free(c.buf);
    ESP_LOGI(kTag, "[SING] 「%s」を%s合成して持った: %s / 音 %u ms", text, when, s_sing_intro ? "OK" : esp_err_to_name(err),
             (unsigned)(s_sing_intro_n * 1000 / kTtsSampleRate));
}

void sing_count_prepare(const char *when) {
    if (s_sing_count) return;
    PreloadCtx c{nullptr, 0, 0};
    const int64_t t1 = esp_timer_get_time();
    const char *const kSingCountText = nk_phrase_sing_count();
    const esp_err_t cerr = nk_tts_synthesize_text_stream(kSingCountText, nk_preload_cb, &c);
#if CONFIG_NK_BOARD_STACKCHAN
    if (cerr == ESP_OK && c.buf && c.n) {
        s_sing_count = c.buf;
        s_sing_count_n = c.n;
        sing_count_find_onsets(c.buf, c.n);
        // 普通の文境界と同じ振幅で末尾の無音を数え、PCM後の待ちに二重に足さない。
        constexpr int kSilenceThreshold = 500;
        size_t voiced_end = c.n;
        while (voiced_end && std::abs(static_cast<int>(c.buf[voiced_end - 1])) <= kSilenceThreshold) --voiced_end;
        if (voiced_end) {
            const int64_t tail_us = static_cast<int64_t>(c.n - voiced_end) * 1000000 / kTtsSampleRate;
            s_sing_count_gap_after_pcm_us = std::max<int64_t>(0, kSingCountGapUs - tail_us);
            ESP_LOGI(kTag, "[SING COUNT GAP] samples=%u tail=%u wait_us=%u", (unsigned)c.n,
                     (unsigned)(c.n - voiced_end), (unsigned)s_sing_count_gap_after_pcm_us);
        }
    } else if (c.buf) {
        heap_caps_free(c.buf);
    }
#else
    if (cerr == ESP_OK && c.buf && c.n) { s_sing_count = c.buf; s_sing_count_n = c.n; }
    else if (c.buf) heap_caps_free(c.buf);
#endif
    ESP_LOGI(kTag, "[SING] 「%s」を%s合成して持った: %s / 音 %u ms / 合成 %u ms", kSingCountText, when,
             s_sing_count ? "OK" : esp_err_to_name(cerr), (unsigned)(s_sing_count_n * 1000 / kTtsSampleRate),
             (unsigned)((esp_timer_get_time() - t1) / 1000));
}

#if CONFIG_NK_BOARD_STACKCHAN
// 曲名とカウントは同じ再生リングを通し、曲名ごとのDSP作業領域を持たない。
static bool sing_queue_prepared_pcm(const int16_t *pcm, size_t samples) {
    HtsPlayStreamCtx ctx;
    const bool accepted = nk_stream_consumer_cb(pcm, samples, samples, &ctx);
    nk_consumer_flush();
    return accepted;
}

void sing_play_task(void *arg) {
    auto *sp = static_cast<SingPlay *>(arg);
    // 曲名の発声の終わりから一定の間で数え始め、数え終わったら歌う。全曲 PCM の割合は待たない（DLS-081）。
    // カウント中にも歌の合成が進む。カウントが使えなければ歌い出し時刻の見積もりを使う。
    const bool after_title = s_sing_count != nullptr;
    constexpr int64_t kCountAfterTitleUs = 500000;
    const int64_t count_len_us = s_sing_count
        ? (int64_t)s_sing_count_n * 1000000 / kTtsSampleRate + s_sing_count_gap_after_pcm_us : 0;
    const SingPreface *preface = sp->preface;
    while (!s_abort_requested.load()) {
        if (sp->pcm.load()) {
            // 合成タスクが曲のバッファを知らせた直後から、準備済みの案内を裏で流す。
            if (preface) {
                ESP_LOGI(kTag, "[SING PREFACE] 並行再生 title=%s", preface->text);
                // 積む関数は大半を積み終わるまで戻らないので、首には積む前に鳴り始めの予定を渡す（DLS-083）
                const int64_t title_start = std::max(esp_timer_get_time(), s_audio_next_us);
                nk_head_sing_title(title_start, title_start + (int64_t)preface->samples * 1000000 / kTtsSampleRate
                                                    - preface->tail_us);
                if (sing_queue_prepared_pcm(preface->pcm, preface->samples)) {
                    sp->preface_end_us = s_audio_next_us;
                } else if (!s_abort_requested.load()) {
                    ESP_LOGW(kTag, "[SING PREFACE] 曲名を再生できない");
                }
                preface = nullptr;
            }
            if (after_title) {
                // 曲名の発声の終わり = 音の終わり − 末尾の無音。曲名を言っていなければすぐ数える
                const int64_t voiced_end = sp->preface_end_us ? sp->preface_end_us - sp->preface->tail_us
                    : sp->title_end_us ? sp->title_end_us - sp->title_tail_us : 0;
                if (esp_timer_get_time() >= voiced_end + kCountAfterTitleUs) break;
            } else if (esp_timer_get_time() >= sp->start_at.load() - count_len_us) {
                break;
            }
        } else if (sp->finished.load()) {
            break;  // 1句もできずに終わった
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    int64_t song_start = 0;
    if (s_sing_count && sp->pcm.load() && !s_abort_requested.load()) {
        sp->ready_at_count = sp->ready.load();
        sp->count_us = esp_timer_get_time();
        // 積み終わってからでは「3」「2」が過ぎている（実機で約 2.1 秒後）。積む前に鳴り始めの予定を渡す（DLS-083）
        nk_head_sing_count(std::max(esp_timer_get_time(), s_audio_next_us), s_sing_count_onset_ms, s_sing_count_onsets);
        sp->ok = sing_queue_prepared_pcm(s_sing_count, s_sing_count_n);
        ESP_LOGI(kTag, "[SING COUNT] 積み終わり: 音の頭は %d ms 前", (int)((esp_timer_get_time() - (s_audio_next_us
                 - (int64_t)s_sing_count_n * 1000000 / kTtsSampleRate)) / 1000));
        const int64_t after_count = s_nk_play_end_us + s_sing_count_gap_after_pcm_us;
        song_start = after_title ? after_count : std::max(sp->start_at.load(), after_count);
        // StackChan は数え終わって上を向いて止まってから 0.5 秒で歌い出す（DLS-083。ユーザー指定）。
        // 首が無ければ -1 で待たない。首が着かないまま 6 秒たったら、首を待たずに歌う
        constexpr int64_t kSongAfterHeadUpUs = 500000, kHeadUpTimeoutUs = 6000000;
        const int64_t head_wait_from = esp_timer_get_time();
        int64_t head_up = 0;
        while (sp->ok && !s_abort_requested.load() && (head_up = nk_head_sing_up_ready_us()) == 0
               && esp_timer_get_time() - head_wait_from < kHeadUpTimeoutUs)
            vTaskDelay(pdMS_TO_TICKS(5));
        if (head_up > 0) {
            song_start = std::max(song_start, head_up + kSongAfterHeadUpUs);
            ESP_LOGI(kTag, "[SING HEAD] 上を向いて止まったのはカウントの終わりから %d ms、歌い出しはその %d ms 後",
                     (int)((head_up - s_nk_play_end_us) / 1000), (int)(kSongAfterHeadUpUs / 1000));
        } else if (head_up == 0) {
            ESP_LOGW(kTag, "[SING HEAD] 首が上を向かないまま %d ms たった: 首を待たずに歌う", (int)(kHeadUpTimeoutUs / 1000));
        }
    }
    while (sp->ok && !s_abort_requested.load()
           && esp_timer_get_time() < song_start)
        vTaskDelay(pdMS_TO_TICKS(5));
    const int16_t *pcm = sp->pcm.load();
    if (pcm && !s_abort_requested.load()) {
        HtsPlayStreamCtx ctx;
        ctx.t_request = (uint32_t)(esp_timer_get_time() / 1000);
        ctx.underruns = &sp->underruns;
        const size_t total = sp->total.load();
        size_t pos = 0;
        while (sp->ok && !s_abort_requested.load()) {
            // 512 に満たない端数は、合成が終わった後の最後の 1 回だけ渡す。
            // finished を先に読む（finished の後は ready が増えない）。
            const bool fin = sp->finished.load();
            const size_t ready = sp->ready.load();
            if (pos >= ready || (!fin && ready - pos < 512)) {
                if (fin) break;
                vTaskDelay(pdMS_TO_TICKS(10));
                if (sp->first_us) sp->wait_ms += 10;
                continue;
            }
            const size_t m = ready - pos < 512 ? ready - pos : 512;
            if (!sp->first_us && pos + m >= std::min(total, kTtsPrerollSamples)) {
                // DLS-095: この呼び出しでためた頭（曲の 0 標本目から）をスピーカーへ渡す。鳴り始めは、それまでに渡した音の鳴り終わりの後
                nk_subtitle_lyrics_start(std::max(esp_timer_get_time(), s_nk_play_end_us));
                sp->first_us = esp_timer_get_time();
                sp->ready_at_start = ready;
                nk_head_sing_song(sp->first_us);
            }
            sp->ok = nk_stream_consumer_cb(pcm + pos, m, total, &ctx);
            pos += m;
        }
        nk_consumer_flush();
    }
    sp->done.store(true);
    vTaskDelete(nullptr);
}
#else
void sing_play_task(void *arg) {
    auto *sp = static_cast<SingPlay *>(arg);
    // 歌い出してよい時刻（start_at）から逆算して、数え終わりが歌い出しの kSingCountGapUs 前になる時刻に数え始める。
    // もう過ぎていたらすぐ数え、歌い出しをその分だけ遅らせる（遅らせる向きは合成が間に合う向き）
    const int64_t count_len_us = s_sing_count ? (int64_t)s_sing_count_n * 1000000 / kTtsSampleRate + kSingCountGapUs : 0;
    while (!s_abort_requested.load() && !(sp->pcm.load() && esp_timer_get_time() >= sp->start_at.load() - count_len_us)) {
        if (sp->finished.load() && !sp->pcm.load()) break;      // 1 句もできずに終わった
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (s_sing_count && sp->pcm.load() && !s_abort_requested.load()) {
        HtsPlayStreamCtx cctx;
        sp->count_us = esp_timer_get_time();
        cctx.t_request = (uint32_t)(sp->count_us / 1000);
        bool ok = true;
        for (size_t pos = 0; ok && pos < s_sing_count_n; pos += 512)
            ok = nk_stream_consumer_cb(s_sing_count + pos, std::min<size_t>(512, s_sing_count_n - pos), s_sing_count_n, &cctx);
        nk_consumer_flush();
        // 数え終わり（スピーカーの待ち行列が流し終える予定の時刻）の kSingCountGapUs 後で、かつ start_at 以後に歌い出す
        while (ok && !s_abort_requested.load()
               && esp_timer_get_time() < std::max(sp->start_at.load(), s_nk_play_end_us + kSingCountGapUs))
            vTaskDelay(pdMS_TO_TICKS(5));
    }
    const int16_t *pcm = sp->pcm.load();
    if (pcm && !s_abort_requested.load()) {
        HtsPlayStreamCtx ctx;
        ctx.t_request = (uint32_t)(esp_timer_get_time() / 1000);
        const size_t total = sp->total.load();
        size_t pos = 0;
        while (sp->ok && !s_abort_requested.load()) {
            // 512 に満たない端数は、合成が終わった後の最後の 1 回だけ渡す。nk_stream_consumer_cb は残りの容量を見ずに写すので、
            // 途中で端数を渡すと、たまった量が 512 の倍数からずれ、後の 512 がバッファ（8,192 / 2,048）の端を越えて書く。
            // finished を先に読む（finished の後は ready が増えない）。
            const bool fin = sp->finished.load();
            const size_t ready = sp->ready.load();
            if (pos >= ready || (!fin && ready - pos < 512)) {
                if (fin) break;
                vTaskDelay(pdMS_TO_TICKS(10));
                if (sp->first_us) sp->wait_ms += 10;
                continue;
            }
            const size_t m = ready - pos < 512 ? ready - pos : 512;
            if (!sp->first_us) sp->first_us = esp_timer_get_time();
            sp->ok = nk_stream_consumer_cb(pcm + pos, m, total, &ctx);
            pos += m;
        }
        nk_consumer_flush();
    }
    sp->done.store(true);
    vTaskDelete(nullptr);
}
#endif

#if CONFIG_NK_BOARD_STACKCHAN
// DLS-095: 歌詞の字幕。曲を解析して、句ごとのかな（'\n' でつなぐ）と始まりの時刻・長さを字幕へ渡す。解析の領域（約 13 KB）は PSRAM に一時的に取る。
// 読めない曲は何もしない（歌の合成が同じ解析で失敗を知らせる）
static void sing_lyrics_begin(const char *score, int key) {
    auto *song = static_cast<nk_sing_song *>(heap_caps_malloc(sizeof(nk_sing_song), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    char *texts = static_cast<char *>(heap_caps_malloc(NK_SING_TEXT_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    auto *t0 = static_cast<float *>(heap_caps_malloc(sizeof(float) * 2 * NK_SING_MAX_PHRASES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    char err[64];
    // DLS-320: 英字の歌詞の英語の曲は、歌うときと同じ音素の譜で句の時刻を取り、字幕には書いた語（Twinkle, twinkle, little star,）を出す。
    // 句は休符で区切るので、元の曲の句と音素の譜の句は 1 対 1
    const bool en_words = nk_en_lyrics_needed(score) != 0;
    char *phonemes = en_words ? nk_tts_sing_en_score(score, err, sizeof err) : nullptr;
    const char *parse_score = en_words ? phonemes : score;
    const bool parsed = song && texts && t0 && parse_score && nk_sing_parse(parse_score, key, song, err, sizeof err) == 0;
    const int en_phrases = parsed && en_words ? nk_en_lyrics_display(score, texts, NK_SING_TEXT_BYTES) : -1;
    if (parsed && en_words && en_phrases != song->n_phrases) {
        ESP_LOGW(kTag, "[SING LYRICS] 英語の歌詞の句の数が合わない（語 %d、譜 %d）。字幕を出さない", en_phrases, song->n_phrases);
    } else if (parsed && song->lang == NK_SING_LANG_EN && !en_words) {
        // 音素の記号だけの譜（PC の前処理が書いたもの）は元の語が無い。記号を字幕に出さない
        ESP_LOGI(kTag, "[SING] 音素の譜の英語の曲は歌詞の字幕を出さない");
    } else if (parsed) {
        float *dur = t0 + NK_SING_MAX_PHRASES;
        size_t used = 0;
        int n = 0;
        for (int p = 0; p < song->n_phrases && n < NK_SING_MAX_PHRASES; ++p) {
            const nk_sing_phrase &ph = song->phrase[p];
            if (ph.count == 0) continue;
            if (!en_words) {
                const char *kana = song->text + ph.text_off;
                const size_t len = std::strlen(kana);
                if (used + len + 2 > NK_SING_TEXT_BYTES) break;
                if (n > 0) texts[used++] = '\n';
                std::memcpy(texts + used, kana, len);
                used += len;
            }
            const nk_sing_unit &first = song->unit[ph.first], &last = song->unit[ph.first + ph.count - 1];
            t0[n] = first.t0;
            dur[n] = last.t0 + last.dur - first.t0;
            ++n;
        }
        if (!en_words) texts[used] = 0;
        nk_subtitle_lyrics_begin(texts, t0, dur, n);
        ESP_LOGI(kTag, "[SING LYRICS] 句 %d を字幕に渡した%s", n, en_words ? "（英語の語）" : "");
    }
    nk_tts_sing_en_free(phonemes);
    heap_caps_free(song);
    heap_caps_free(texts);
    heap_caps_free(t0);
}
#endif

// 句ごとに合成しながら鳴らす（sing32 DLS-010）。歌の前に「歌を歌うね。」（間）「<曲名>。」と言って（DLS-339）、合成の待ちを埋める。
void do_sing(bool dry, int key) {
    s_singing.store(true);
    s_playing.store(true);
    s_abort_requested.store(false);
    nk_imu_suspend();
    const char *score = s_song_text ? s_song_text : "";
    const int64_t t0 = esp_timer_get_time();
    SingPlay sp;
    bool playing = false;
    if (!dry) {
        dsp_begin_utterance();
        char title[64], line[112];
        // DLS-339: 頭に、起動時に合成してある「歌を歌うね。」をすぐ鳴らし（前の相づち〔sing32 DLS-016〕の代わり。合成の待ちを埋める）、
        // kSingIntroGapUs の間をおいて曲名だけを言う。「歌を歌うね。」を持てなかったときは、曲名とつないで合成する
        sing_intro_prepare("歌う前に");      // 起動時に作れていれば何もしない
        const char *const intro_text = nk_phrase_sing_intro();
        const bool lead = s_sing_intro != nullptr && play_voice_pcm_shared(s_sing_intro, s_sing_intro_n);
        if (lead) {
            static const int16_t kZeros[512] = {};
            for (size_t left = static_cast<size_t>(kSingIntroGapUs * kTtsSampleRate / 1000000); left > 0 && !s_abort_requested.load();) {
                const size_t n = std::min(left, sizeof kZeros / sizeof kZeros[0]);
                if (!play_voice_pcm_silence(kZeros, n)) break;
                left -= n;
            }
        }
        const bool en = nk_tts_lang_en();   // DLS-318: 前置きは声の言語で（英語の声は英語の曲しか歌わない）
        if (nk_tts_sing_title(score, title, sizeof title)) {
            std::snprintf(line, sizeof line, "%s%s%s", lead ? "" : intro_text, title, en ? "." : "。");
        } else std::snprintf(line, sizeof line, "%s", lead ? "" : nk_phrase_sing_plain());
#if CONFIG_NK_BOARD_STACKCHAN
        if (s_sing_count) {
            const uint8_t rate = nk_tts_get_rate_x100();
            const double k = nk_tts_params().k;
            for (const auto &preface : s_sing_prefaces) {
                if (preface.pcm && preface.rate == rate && preface.k == k && std::strcmp(line, preface.text) == 0) {
                    sp.preface = &preface;
                    break;
                }
            }
        }
        nk_head_sing_begin();
        sing_lyrics_begin(score, key);   // DLS-095: 歌詞の字幕（歌の音が鳴り始めるまでは出ない）
        if (!sp.preface && !line[0]) {
            sp.title_end_us = std::max(esp_timer_get_time(), s_audio_next_us);   // DLS-339: 曲名が無い。「歌を歌うね。」と間の後に数える
        } else if (!sp.preface) {
            nk_head_sing_title(std::max(esp_timer_get_time(), s_audio_next_us), INT64_MAX);   // DLS-339: 揺れは「歌を歌うね。」と間の後の曲名から
            HtsPlayStreamCtx fctx;
            fctx.t_request = (uint32_t)(t0 / 1000);
            const esp_err_t ferr = nk_tts_synthesize_text_stream(line, nk_stream_consumer_cb, &fctx);
            nk_consumer_flush();
            sp.title_end_us = s_audio_next_us;
            sp.title_tail_us = (int64_t)nk_tts_last_tail_samples() * 1000000 / kTtsSampleRate;
            nk_head_sing_title_end(sp.title_end_us - sp.title_tail_us);
            ESP_LOGI(kTag, "[SING] 前置き「%s%s%s」%s（%u ms）", lead ? intro_text : "", lead ? "（間）" : "", line,
                     ferr == ESP_OK ? "" : "は言えなかった", (unsigned)((esp_timer_get_time() - t0) / 1000));
        }
#else
        HtsPlayStreamCtx fctx;
        fctx.t_request = (uint32_t)(t0 / 1000);
        const esp_err_t ferr = line[0] ? nk_tts_synthesize_text_stream(line, nk_stream_consumer_cb, &fctx) : ESP_OK;
        nk_consumer_flush();            // 鳴り終わるのは待たない（残りはスピーカーの待ち行列が流す）。すぐ歌の合成に入る
        ESP_LOGI(kTag, "[SING] 前置き「%s%s%s」%s（%u ms）", lead ? intro_text : "", lead ? "（間）" : "", line, ferr == ESP_OK ? "" : "は言えなかった", (unsigned)((esp_timer_get_time() - t0) / 1000));
#endif
        sing_count_prepare("歌う前に");      // 起動時に作れていれば何もしない
        playing = xTaskCreatePinnedToCore(sing_play_task, "nk_singplay", 6144, &sp, 4, nullptr, 1) == pdPASS;
        if (!playing) ESP_LOGW(kTag, "[SING] 再生のタスクを作れない");
    }
    int16_t *pcm = nullptr;
    size_t n = 0;
    nk_sing_report_t rep{};
    if (!dry && !playing) std::snprintf(rep.error, sizeof rep.error, "再生のタスクを作れない");
    const esp_err_t err = (dry || playing)
        ? nk_tts_sing_render(score, key, &pcm, &n, sing_should_abort, &rep, playing ? sing_ready_cb : nullptr, &sp)
        : ESP_FAIL;
    const uint32_t wall_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    if (err != ESP_OK) {
        if (s_abort_requested.load()) ESP_LOGI(kTag, "[SING] 途中で止めました");
        else ESP_LOGW(kTag, "[SING] 失敗: %s（%s）", rep.error, esp_err_to_name(err));
        if (playing) s_abort_requested.store(true);      // 途中まで鳴らしていたら止める
    } else {
        ESP_LOGI(kTag, "[SING] 合成完了: 句 %d / 音 %d / 曲 %u ms / 合成 %u ms（全体 %u ms）/ 合成÷音の最大 = %u.%03u / PCM %u B / PSRAM の空き 合成前 %u B・今 %u B / 移調 %+d%s",
                 rep.phrases, rep.units, (unsigned)rep.audio_ms, (unsigned)rep.synth_ms, (unsigned)wall_ms,
                 (unsigned)(rep.worst_x1000 / 1000), (unsigned)(rep.worst_x1000 % 1000), (unsigned)rep.pcm_bytes,
                 (unsigned)rep.psram_free_before, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), rep.key,
                 dry ? "（dry: 音は鳴らさない）" : "");
    }
    if (playing) {
        sp.finished.store(true);
        while (!sp.done.load()) vTaskDelay(pdMS_TO_TICKS(10));
        const bool completed = err == ESP_OK && sp.ok && !s_abort_requested.load();
        if (completed) flush_silence_and_wait();
        else M5.Speaker.stop(kVoiceChannel);
        dsp_log_utterance();
#if CONFIG_NK_BOARD_STACKCHAN
        if (sp.preface_end_us && sp.count_us) {
            ESP_LOGI(kTag, "[SING PREFACE] count_gap_ms=%d",
                     (int)((sp.count_us - sp.preface_end_us + sp.preface->tail_us) / 1000));
        } else if (sp.title_end_us && sp.count_us) {
            ESP_LOGI(kTag, "[SING TITLE] count_gap_ms=%d tail_ms=%d",
                     (int)((sp.count_us - sp.title_end_us + sp.title_tail_us) / 1000), (int)(sp.title_tail_us / 1000));
        }
        if (sp.first_us) {
            ESP_LOGI(kTag, "[SING PCM] ready_at_count=%u ready_at_start=%u total=%u underruns=%d",
                     (unsigned)sp.ready_at_count, (unsigned)sp.ready_at_start, (unsigned)sp.total.load(), sp.underruns);
        }
#endif
        ESP_LOGI(kTag, "[SING] 再生終了 completed=%d / 数え始めまで %u ms / 歌い出しまで %u ms / 途中で合成を待った時間 %u ms", (int)completed,
                 (unsigned)(sp.count_us ? (sp.count_us - t0) / 1000 : 0),
                 (unsigned)(sp.first_us ? (sp.first_us - t0) / 1000 : 0), (unsigned)sp.wait_ms);
    }
    if (pcm) heap_caps_free(pcm);
#if CONFIG_NK_BOARD_STACKCHAN
    nk_subtitle_end();   // DLS-095: 歌詞の字幕を消す
    nk_head_sing_end();
#endif
    nk_imu_resume();
    s_playing.store(false);
    s_singing.store(false);
}

// DLS-338: 物語。「お話を始めるね」→ 間（kStoryIntervalMs）→ 題名 → 本文（頭の ###SN で遅く）を、ふつうの発話（play_phrase）で順に話す。
// StackChan の首は、題名の間は歌の前置きと同じ左右の揺れ、本文の間は歌と同じ動き（上を向き、口が開いている間に揺れる）。
// 途中で止められたら（タップ・stop）、残りは話さない。
constexpr uint32_t kStoryIntervalMs = 800;
void do_story(uint8_t index) {
    nk_listen_story_parts_t parts;
    if (!nk_listen_story_parts(index, nk_tts_lang_en(), &parts)) return;
    ESP_LOGI(kTag, "[STORY] %u: %s", (unsigned)index, parts.title);
    if (!play_phrase(parts.intro, true) || s_abort_requested.load()) return;
    for (uint32_t waited = 0; waited < kStoryIntervalMs && !s_abort_requested.load(); waited += 20) vTaskDelay(pdMS_TO_TICKS(20));
    if (s_abort_requested.load()) return;
#if CONFIG_NK_BOARD_STACKCHAN
    nk_head_sing_begin();
    nk_head_sing_title(esp_timer_get_time(), INT64_MAX);
    struct HeadEnd { ~HeadEnd() { nk_head_sing_end(); } } head_end;
#endif
    const bool title_ok = play_phrase(parts.title, true);
#if CONFIG_NK_BOARD_STACKCHAN
    nk_head_sing_title_end(esp_timer_get_time());
#endif
    if (!title_ok || s_abort_requested.load()) return;
#if CONFIG_NK_BOARD_STACKCHAN
    nk_head_sing_song(esp_timer_get_time());
#endif
    const bool body_ok = play_phrase(parts.body, true);
    ESP_LOGI(kTag, "[STORY] 終わり completed=%d", (int)body_ok);
}

void voice_task(void *arg) {
    VoiceMessage msg;
    while (true) {
        bool received = false;
        {
            VoiceAudioGuard guard;
            // Claim a dequeue under the same lock as microphone ownership.
            // Blocking here would keep listen_acquire waiting on an idle queue.
            if (!s_listen_owned && !s_model_write_owned && xQueueReceive(s_voice_queue, &msg, 0) == pdTRUE) {
                s_worker_busy.store(true);
                received = true;
            }
        }
        if (received) {
            if (msg.type == VOICE_MSG_SAY) {
                if (!msg.ticket || s_tracked.load() == (msg.ticket | NK_SPEECH_PENDING)) {
                    const bool completed = play_phrase(msg.text, msg.exact, msg.diag, msg.verbose, msg.t_req_us);
                    if (msg.ticket) {
                        VoiceAudioGuard guard;
                        // Publish DONE only after the worker becomes available;
                        // a quiz may immediately enqueue its next question.
                        s_worker_busy.store(false);
                        auto expected = msg.ticket | NK_SPEECH_PENDING;
                        s_tracked.compare_exchange_strong(expected, msg.ticket |
                            (completed ? NK_SPEECH_DONE : NK_SPEECH_CANCELLED));
                    }
                }
            } else if (msg.type == VOICE_MSG_SAY_WAV_ONLY) {
                s_abort_requested.store(false);
                s_playing.store(true);
                nk_imu_suspend();
                dsp_begin_utterance();
                play_phrase_wav_fallback(msg.text);
                nk_imu_resume();
                s_playing.store(false);
            } else if (msg.type == VOICE_MSG_TEST_QUANT) {
                do_play_test_quant(msg.quant_mode, msg.text);
            } else if (msg.type == VOICE_MSG_SING) {
                do_sing(msg.diag, (int)msg.quant_mode - 64);
            } else if (msg.type == VOICE_MSG_STORY) {
                do_story(msg.quant_mode);
            }
            s_worker_busy.store(false);
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
}

} // namespace

esp_err_t voice_player_init(void) {
    struct InitDone {
        ~InitDone() { s_voice_init_done.store(true); }
    } init_done;
    // 声（TTS）の初期化。重みは model 区画、辞書は dict・userdict 区画から読む（ファイルシステムは使わない。DLS-234）
    nk_tts_set_boundary_cb(nk_boundary_cb);
    nk_tts_set_progress_cb(nk_boot_progress);
    esp_err_t hts_err = nk_tts_init();
    show_boot_voice_name();
    if (hts_err != ESP_OK) {
        ESP_LOGW(kTag, "nk_tts_init failed (%s)。声は使えない（WAV の予備は無い）", esp_err_to_name(hts_err));
    } else {
        nk_fillers_preload();
        sing_count_prepare("起動時に");      // 歌い出しの直前の「3、2、1。」（sing32 DLS-017）
        sing_intro_prepare("起動時に");      // DLS-339: 「歌を歌うね。」
#if CONFIG_NK_BOARD_STACKCHAN
        nk_boot_progress("歌の前置き", 97);
        // DLS-318: 英語の声は、英語の曲名の前置きを合成する（本体の英語の曲 ID 0・1）
        if (nk_tts_lang_en())
            for (size_t i = 0; i < sizeof(s_sing_prefaces) / sizeof(s_sing_prefaces[0]); ++i) s_sing_prefaces[i].text = kSingPrefaceTextEn[i];
        for (auto &preface : s_sing_prefaces) sing_prepare_preface(preface);
#endif
        nk_boot_progress("FILLER 9/9", 100);
    }

    if (s_voice_queue == nullptr) {
        if (!s_audio_mutex) s_audio_mutex = xSemaphoreCreateMutex();
        if (!s_audio_mutex) return ESP_ERR_NO_MEM;
        s_voice_queue = xQueueCreate(4, sizeof(VoiceMessage));
        if (!s_voice_queue) return ESP_ERR_NO_MEM;
        // コア0で優先度3（サンプリングタスクより低く、BLE/UIタスクと同等）で実行
        // HTS 合成とフロントエンド処理のためスタックを 32KB に拡大
        // 失敗を黙って見逃すと、発話のキューが空のまま誰も取り出さなくなる。原因（内部 DRAM の断片化）が分かる値を出す。
        const BaseType_t rc = xTaskCreatePinnedToCore(voice_task, "nk_voice", nk::kVoiceStackBytes, nullptr, 3, nullptr, 0);
        if (rc != pdPASS) {
            ESP_LOGE(kTag, "nk_voice task create failed: rc=%d stack=%u B, internal largest free block=%u B",
                     (int)rc, (unsigned)nk::kVoiceStackBytes,
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            return ESP_ERR_NO_MEM;
        }
    }

    return ESP_OK;
}

nk_speech_status_t voice_player_tracked_status(void) { return static_cast<nk_speech_status_t>(s_tracked.load() & 3u); }
bool voice_player_init_finished(void) { return s_voice_init_done.load(); }

static bool say_tracked_locked(const char *text, bool exact) {
    if (!text || !*text || !s_voice_queue || std::strlen(text) >= sizeof(VoiceMessage::text)
        || (s_listen_owned && !s_listen_standby) || s_model_write_owned || s_worker_busy.load() || voice_player_is_playing()
        || uxQueueMessagesWaiting(s_voice_queue) != 0
        || voice_player_tracked_status() == NK_SPEECH_PENDING) return false;
    VoiceMessage &msg = s_send_message;
    msg = VoiceMessage{};
    msg.type = VOICE_MSG_SAY;
    s_next_speech_ticket += 4;
    if (!s_next_speech_ticket) s_next_speech_ticket = 4;
    msg.ticket = s_next_speech_ticket;
    msg.exact = exact;
    std::strcpy(msg.text, text);
    s_tracked.store(msg.ticket | NK_SPEECH_PENDING);
    if (xQueueSend(s_voice_queue, &msg, 0) != pdTRUE) {
        s_tracked.store(msg.ticket | NK_SPEECH_CANCELLED);
        return false;
    }
    return true;
}

nk_say_result_t voice_player_say_diag(const char *text, bool verbose) {
    VoiceAudioGuard guard;
    if (!text || !*text) return NK_SAY_EMPTY;
    if (std::strlen(text) >= sizeof(VoiceMessage::text)) return NK_SAY_TOO_LONG;
    if (!s_voice_queue || !nk_tts_is_ready()) return NK_SAY_NOT_READY;
    if (s_listen_owned && !s_listen_standby) return NK_SAY_LISTENING;
    if (s_model_write_owned) return NK_SAY_MODEL_WRITE;
    if (s_worker_busy.load() || voice_player_is_playing() || uxQueueMessagesWaiting(s_voice_queue) != 0
        || voice_player_tracked_status() == NK_SPEECH_PENDING) return NK_SAY_BUSY;
    VoiceMessage &msg = s_send_message;
    msg = VoiceMessage{};
    msg.type = VOICE_MSG_SAY;
    msg.exact = true; msg.diag = true; msg.verbose = verbose;
    msg.t_req_us = esp_timer_get_time();
    std::strcpy(msg.text, text);
    return xQueueSend(s_voice_queue, &msg, 0) == pdTRUE ? NK_SAY_OK : NK_SAY_QUEUE_FULL;
}

// 歌の受け付けから歌い終わりまでは、曲を書き換えない（do_sing がこの領域をそのまま読む）
static bool song_locked() { return s_worker_busy.load() || voice_player_is_playing() || (s_voice_queue && uxQueueMessagesWaiting(s_voice_queue) != 0); }

bool voice_player_song_clear(void) {
    VoiceAudioGuard guard;
    if (song_locked()) return false;
    s_song_len = 0; if (s_song_text) s_song_text[0] = '\0';
    return true;
}

size_t voice_player_song_bytes(void) { return s_song_len; }

bool voice_player_song_append(const char *line) {
    VoiceAudioGuard guard;
    if (!line) return false;
    if (song_locked()) return false;     // 歌っている間と、歌の命令が待っている間は書き換えない
    if (!s_song_text) {
        s_song_text = static_cast<char *>(heap_caps_malloc(kSongTextBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!s_song_text) return false;
        s_song_text[0] = '\0'; s_song_len = 0;
    }
    const size_t len = std::strlen(line);
    if (s_song_len + len + 2 > kSongTextBytes) return false;
    std::memcpy(s_song_text + s_song_len, line, len);
    s_song_len += len;
    s_song_text[s_song_len++] = '\n';
    s_song_text[s_song_len] = '\0';
    return true;
}

bool voice_player_is_singing(void) { return s_singing.load(); }

bool voice_player_sing_stop(void) {
    if (!s_singing.load()) return false;
    voice_player_stop();
    return true;
}

#if CONFIG_NK_BOARD_STACKCHAN || CONFIG_NK_BOARD_STOPWATCH
bool voice_player_speech_stop(void) {
    {
        VoiceAudioGuard guard;   // voice_player_stop も同じロックを取るので、判定の後に手放す
        if (s_listen_owned) return false;
        const bool active = s_singing.load() || s_worker_busy.load() || voice_player_is_playing()
            || (s_voice_queue && uxQueueMessagesWaiting(s_voice_queue) != 0)
            || voice_player_tracked_status() == NK_SPEECH_PENDING;
        if (!active) return false;
    }
    voice_player_stop();
    return true;
}
#endif

nk_say_result_t voice_player_tell_story(uint8_t index) {
    VoiceAudioGuard guard;
    if (index >= kListenStoryCount) return NK_SAY_EMPTY;
    if (!s_voice_queue || !nk_tts_is_ready()) return NK_SAY_NOT_READY;
    if (s_listen_owned && !s_listen_standby) return NK_SAY_LISTENING;
    if (s_model_write_owned) return NK_SAY_MODEL_WRITE;
    if (s_worker_busy.load() || voice_player_is_playing() || uxQueueMessagesWaiting(s_voice_queue) != 0
        || voice_player_tracked_status() == NK_SPEECH_PENDING) return NK_SAY_BUSY;
    VoiceMessage &msg = s_send_message;
    msg = VoiceMessage{};
    msg.type = VOICE_MSG_STORY;
    msg.quant_mode = index;
    return xQueueSend(s_voice_queue, &msg, 0) == pdTRUE ? NK_SAY_OK : NK_SAY_QUEUE_FULL;
}

nk_say_result_t voice_player_sing(bool dry, int key) {
    VoiceAudioGuard guard;
    if (!s_song_text || s_song_len == 0) return NK_SAY_EMPTY;
    if (key < -24 || key > 24) return NK_SAY_TOO_LONG;
    if (!s_voice_queue || !nk_tts_is_ready()) return NK_SAY_NOT_READY;
    if (s_listen_owned && !s_listen_standby) return NK_SAY_LISTENING;
    if (s_model_write_owned) return NK_SAY_MODEL_WRITE;
    if (s_worker_busy.load() || voice_player_is_playing() || uxQueueMessagesWaiting(s_voice_queue) != 0
        || voice_player_tracked_status() == NK_SPEECH_PENDING) return NK_SAY_BUSY;
    VoiceMessage &msg = s_send_message;
    msg = VoiceMessage{};
    msg.type = VOICE_MSG_SING;
    msg.diag = dry;
    msg.quant_mode = (uint8_t)(key + 64);
    return xQueueSend(s_voice_queue, &msg, 0) == pdTRUE ? NK_SAY_OK : NK_SAY_QUEUE_FULL;
}

const char *voice_player_say_result_text(nk_say_result_t r) {
    switch (r) {
    case NK_SAY_OK: return "受け付けました";
    case NK_SAY_EMPTY: return "文が空です";
    case NK_SAY_TOO_LONG: return "文が長すぎます（127 B まで）";
    case NK_SAY_NOT_READY: return "声が使えません（起動中、または声・辞書の読み込みに失敗しています）";
    case NK_SAY_LISTENING: return "聞き取り中です";
    case NK_SAY_MODEL_WRITE: return "モデル／辞書の書き込み中です（辞書の書き込みの後は、再起動するまでこの状態が続きます）";
    case NK_SAY_BUSY: return "発話中です（終わってからもう一度送ってください）";
    case NK_SAY_QUEUE_FULL: return "発話の待ち行列がいっぱいです";
    }
    return "不明";
}

bool voice_player_say_tracked(const char *text, bool exact) {
    VoiceAudioGuard guard;
    return say_tracked_locked(text, exact);
}

static bool listen_acquire_locked(bool standby) {
    if (!s_audio_mutex || !s_voice_queue || s_listen_owned || s_model_write_owned || s_worker_busy.load()
        || s_playing.load() || M5.Speaker.isPlaying()
        || uxQueueMessagesWaiting(s_voice_queue) != 0
        || voice_player_tracked_status() == NK_SPEECH_PENDING) return false;
    s_listen_owned = true;
    s_listen_standby = standby;
    s_listen_yield.store(false);
    return true;
}

bool voice_player_listen_acquire(void) {
    VoiceAudioGuard guard;
    return listen_acquire_locked(false);
}

bool voice_player_listen_acquire_standby(void) {
    VoiceAudioGuard guard;
    return listen_acquire_locked(true);
}

void voice_player_listen_release(void) {
    VoiceAudioGuard guard;
    s_listen_owned = false;
    s_listen_standby = false;
    s_listen_yield.store(false);
}

bool voice_player_listen_yield_requested(void) { return s_listen_yield.load(); }

bool voice_player_speech_waiting(void) {
    VoiceAudioGuard guard;
    return s_voice_queue && uxQueueMessagesWaiting(s_voice_queue) != 0;
}

bool voice_player_model_write_acquire(void) {
    VoiceAudioGuard guard;
    if (s_listen_owned && s_listen_standby) {
        s_listen_yield.store(true);
        return false;
    }
    if (!s_voice_init_done.load() || !s_audio_mutex || !s_voice_queue || s_model_write_owned || s_listen_owned
        || s_worker_busy.load() || s_playing.load() || M5.Speaker.isPlaying()
        || uxQueueMessagesWaiting(s_voice_queue) != 0
        || voice_player_tracked_status() == NK_SPEECH_PENDING) return false;
    s_model_write_owned = true;
    return true;
}

void voice_player_model_write_release(void) {
    VoiceAudioGuard guard;
    s_model_write_owned = false;
}

bool voice_player_listen_reply(const char *text) {
    VoiceAudioGuard guard;
    if (!s_listen_owned) return false;
    s_listen_owned = false;
    return say_tracked_locked(text, true);
}

bool voice_player_audio_lock(bool listen_owner) {
    // A cue while the wake-word standby holds the microphone: ask it to release, then wait (bounded) instead of dropping the cue.
    int64_t deadline = 0;
    for (;;) {
        if (s_audio_mutex) xSemaphoreTake(s_audio_mutex, portMAX_DELAY);
        if (!listen_owner && s_listen_owned && s_listen_standby && !s_model_write_owned) {
            s_listen_yield.store(true);
            if (s_audio_mutex) xSemaphoreGive(s_audio_mutex);
            const int64_t now = esp_timer_get_time();
            if (!deadline) deadline = now + 2500000;
            if (now >= deadline) return false;
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        if (s_model_write_owned || s_listen_owned != listen_owner) {
            if (s_audio_mutex) xSemaphoreGive(s_audio_mutex);
            return false;
        }
        return true;
    }
}

void voice_player_audio_unlock(void) {
    if (s_audio_mutex) xSemaphoreGive(s_audio_mutex);
}

bool voice_player_say(const char *text) {
    VoiceAudioGuard guard;
    if ((s_listen_owned && !s_listen_standby) || s_model_write_owned) return false;
    if (text == nullptr || *text == '\0' || s_voice_queue == nullptr) {
        return false;
    }
    if (std::strlen(text) >= sizeof(VoiceMessage::text)) return false;
    VoiceMessage &msg = s_send_message;
    msg = VoiceMessage{};
    msg.type = VOICE_MSG_SAY;
    msg.quant_mode = 0;
    std::strncpy(msg.text, text, sizeof(msg.text) - 1);
    msg.text[sizeof(msg.text) - 1] = '\0';

    cancel_tracked();
    if (s_playing.load()) {
        s_abort_requested.store(true);
        M5.Speaker.stop(kVoiceChannel);
        xQueueReset(s_voice_queue);
    }

    return xQueueSend(s_voice_queue, &msg, 0) == pdTRUE;
}

bool voice_player_is_playing(void) {
    return s_playing.load() || M5.Speaker.isPlaying(kVoiceChannel);
}

bool voice_player_mouth_open(void) {
    // M5 の音量が 0 になるのは音量 0（消音）のときだけ（ES8311 の板でも、音量 1 以上は M5 の音量 1 以上）
    if (M5.Speaker.getVolume() == 0 || !M5.Speaker.isPlaying(kVoiceChannel)) return false;
    const uint32_t tick = static_cast<uint32_t>(esp_timer_get_time() / kEnvelopePeriodUs);
    const auto &slot = s_envelope[tick % kEnvelopeSlots];
    return slot.tick.load(std::memory_order_acquire) == tick
        && slot.level.load(std::memory_order_relaxed) >= 500;
}

void voice_player_stop(void) {
    VoiceAudioGuard guard;
    if (s_listen_owned) return;
    cancel_tracked();
    s_abort_requested.store(true);
    M5.Speaker.stop(kVoiceChannel);
    if (s_voice_queue != nullptr) {
        xQueueReset(s_voice_queue);
    }
}

void voice_player_set_volume(uint8_t volume) {
    // 音量（論理音量。保存値の意味の 0〜255）の唯一の入口。ES8311 の板では、M5 の音量は 255 に固定し、REG32 が音量の分を下げる。
    // 下げる変更と、鎖が旧い鎖のとき（REG32 が 0xFF と確かめられた・分からない。リミッタ切）の変更は、すぐ効かせる。下げる変更は M5 の音量を
    // 基準から比例して下げる（次の発話の頭で REG32 に移る）。REG32 で下げている間（リミッタ入を含む）の引き上げは、REG32 を書き直す次の発話の頭
    // （か Speaker.begin の後）まで遅らせる（REG32 は I2C で、IMU を止めた場所でしか書けない。キュー済みの PCM に後ろの利得の増えた分が掛かって
    // 割れるのも防ぐ。nk::dsp::volume_change_immediate）。
    const bool guarded = s_dsp_guard.load();   // atomic はロックの外で読む
    bool deferred;
    uint8_t current;
    portENTER_CRITICAL(&s_vol_mux);
    current = s_vol_applied.load();
    deferred = !nk::dsp::volume_change_immediate(guarded, current, volume);
    if (deferred) {
        s_volume_pending = volume;
    } else {
        s_volume_pending = -1;
        dsp_set_m5_volume_locked(nk::dsp::immediate_m5(guarded, s_base_m5, s_base_v, M5.Speaker.getVolume(), volume));
        s_vol_applied.store(volume);
    }
    portEXIT_CRITICAL(&s_vol_mux);
    if (deferred) ESP_LOGI(kTag, "[DSP] 音量 %u への引き上げは、REG32 を書き直せる次の発話の頭（か Speaker.begin の後）から（今は %u のまま。下げる変更はすぐ効く）",
                           (unsigned)volume, (unsigned)current);
}

int voice_player_pending_volume(void) {
    portENTER_CRITICAL(&s_vol_mux);
    const int pending = s_volume_pending;
    portEXIT_CRITICAL(&s_vol_mux);
    return pending;
}

uint8_t voice_player_get_volume(void) {
    return s_vol_applied.load();   // 論理音量（M5 に入っている音量ではない。ES8311 の板では M5 の音量は 255）
}

// DLS-223: 声の話す速さ。範囲は voice_config.h と nk_rate.h で同じ（食い違えば、ここで build が止まる）。
static_assert(NK_VOICE_RATE_MIN_X100 == NK_RATE_MIN_X100 && NK_VOICE_RATE_MAX_X100 == NK_RATE_MAX_X100
              && NK_VOICE_RATE_STEP_X100 == NK_RATE_STEP_X100 && NK_VOICE_RATE_DEFAULT_X100 == NK_RATE_DEFAULT_X100,
              "話す速さの範囲は voice_config.h と nk_rate.h で同じにする");

// nk_voice_config の値を sanoTTS に渡すだけ。値の検査は両側（voice_config と nk_tts）で行うので、ここでは通らなかったときに知らせるだけ。
void voice_player_apply_rate_config(void) {
    const uint8_t rate = nk_voice_config_get_rate_x100();
    if (!nk_tts_set_rate_x100(rate)) {
        ESP_LOGW(kTag, "[RATE] 話す速さ %u を受け付けられない（70〜150 の 5 刻み）。変えない", (unsigned)rate);
        return;
    }
    ESP_LOGI(kTag, "[RATE] 話す速さ %u.%02u 倍。次の発話の頭から効く", (unsigned)(rate / 100), (unsigned)(rate % 100));
}

// DLS-221: 声のリミッタ・5 kHz の EQ。要求を置くだけで、次の発話の頭（dsp_begin_utterance）で取り込む。
bool voice_player_set_dsp(uint8_t limiter, uint8_t eq, uint8_t eq_cut_db) {
    if (limiter > 1 || eq > 1 || eq_cut_db > nk::dsp::kEqCutMaxDb) return false;
    s_dsp_req.store(nk::dsp::pack_request(limiter != 0, eq != 0, eq_cut_db));
    ESP_LOGI(kTag, "[DSP] 設定を受けた: リミッタ=%s EQ=%s（5 kHz を -%u dB）。次の発話の頭から効く",
             limiter ? "入" : "切", eq ? "入" : "切", (unsigned)eq_cut_db);
    return true;
}

void voice_player_apply_dsp_config(void) {
    const nk_voice_dsp_config_t dsp = nk_voice_config_get_dsp();
    voice_player_set_dsp(dsp.limiter, dsp.eq, dsp.eq_cut_db);
}

// M5Unified は Speaker.begin() のたびに ES8311 の REG32 を 0xFF に戻す。IMU を止めて idle にしてから呼ぶこと。
void voice_player_after_speaker_begin(void) {
    s_reg32 = nk::dsp::kDacRegMax;   // M5Unified が 0xFF を書いた（書けていなければ、A が入のとき dsp_reconcile が読み直して確かめる）
    s_reg32_known = true;
    dsp_reconcile(true, "Speaker.begin の後");
}

// DLS-246: M5.Speaker.begin() の前に呼ぶ。M5Unified は begin のたびに REG32 を 0xFF へ戻すので、M5 の音量 255 のまま begin すると、REG32 を書き直す
// （voice_player_after_speaker_begin）までの間、255 × 0xFF = G_old(255) = 2.45 倍の鎖になり、その間に鳴る音（合図音など）が大きく出る。
// begin の前に M5 の音量を今の音量 v（旧い鎖: M5 の音量 = v、REG32 = 0xFF）へ戻しておけば、begin の直後の鎖は旧い鎖と同じ G_old(v) で、それより大きくならない。
// begin の後の dsp_reconcile が REG32 を書いて確かめてから、M5 の音量を 255 へ上げる。スピーカーが止まっている（聞き取りのマイクが持っている）間か、
// 起動時に呼ぶ（鳴っている音がないので、音量を下げても聞こえない）。
void voice_player_before_speaker_begin(void) {
    dsp_chain_to_old();
}

// DLS-246: M5.Speaker.end() の前に呼ぶ。end の後、M5Unified は playRaw / tone の中で（begin されていなければ）暗黙に begin し、そのとき REG32 を 0xFF へ戻す。
// 暗黙の begin は voice_player_after_speaker_begin を通らないので、M5 の音量 255 のままだと 255 × 0xFF = 2.45 倍で鳴る。end の前に M5 の音量を v へ戻し、鎖を旧い鎖
// （M5 の音量 = v、REG32 は 0xFF）として記録しておけば、暗黙の begin の後も G_old(v) で、それより大きくならない。REG32 の「想定」は替えない: 暗黙の begin で
// 0xFF に戻っていれば、次の発話の頭の dsp_reconcile の読み直しが「想定と違った」と警告して、計画の値を書き直す（暗黙の begin が起きたことが分かる）。
// end の間（スピーカーが止まっている間）に dsp_reconcile が走っても、旧い鎖のまま（dsp_reconcile の spk_up）。M5 の音量は 255 へ上がらない。
void voice_player_before_speaker_end(void) {
    dsp_chain_to_old();
}

// DLS-027: 量子化別音声再生テスト (0=16-bit PCM, 1=8-bit PCM, 2=4-bit IMA-ADPCM)

void voice_player_play_test_quant(uint8_t quant_mode, const char *text) {
    VoiceAudioGuard guard;
    if ((s_listen_owned && !s_listen_standby) || s_model_write_owned) return;
    if (s_voice_queue == nullptr) return;
    VoiceMessage &msg = s_send_message;
    msg = VoiceMessage{};
    msg.type = VOICE_MSG_TEST_QUANT;
    msg.quant_mode = quant_mode;
    if (text != nullptr) {
        std::strncpy(msg.text, text, sizeof(msg.text) - 1);
        msg.text[sizeof(msg.text) - 1] = '\0';
    } else {
        msg.text[0] = '\0';
    }

    cancel_tracked();
    if (s_playing.load()) {
        s_abort_requested.store(true);
        M5.Speaker.stop(kVoiceChannel);
        xQueueReset(s_voice_queue);
    }

    xQueueSend(s_voice_queue, &msg, 0);
}

void voice_player_say_wav_only(const char *text) {
    VoiceAudioGuard guard;
    if ((s_listen_owned && !s_listen_standby) || s_model_write_owned) return;
    if (text == nullptr || *text == '\0' || s_voice_queue == nullptr) return;
    VoiceMessage &msg = s_send_message;
    msg = VoiceMessage{};
    msg.type = VOICE_MSG_SAY_WAV_ONLY;
    msg.quant_mode = 0;
    std::strncpy(msg.text, text, sizeof(msg.text) - 1);
    msg.text[sizeof(msg.text) - 1] = '\0';

    cancel_tracked();
    if (s_playing.load()) {
        s_abort_requested.store(true);
        M5.Speaker.stop(kVoiceChannel);
        xQueueReset(s_voice_queue);
    }

    xQueueSend(s_voice_queue, &msg, 0);
}
