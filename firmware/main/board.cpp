#include "board.h"

#include <M5Unified.hpp>

#include <cstdlib>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h"

#include "wire_format.h"

static const char *const kTag = "nk-board";

// nk_board_init() が M5.begin() の後で一度だけ決める。それ以前は AtomS3R + Echo Base の値 (従来どおり)。
static bool s_has_display = false;
static bool s_has_imu = false;
static int s_codec_sda = 38;
static int s_codec_scl = 39;
static uint8_t s_board_kind = NK_BOARD_UNKNOWN;   // DLS-280: nk_board_init() が M5.getBoard() から一度だけ決める（BLE の STATUS 0xA5）

bool nk_board_has_display(void) { return s_has_display; }
bool nk_board_has_imu(void) { return s_has_imu; }
uint8_t nk_board_kind(void) { return s_board_kind; }
int nk_board_codec_sda(void) { return s_codec_sda; }
int nk_board_codec_scl(void) { return s_codec_scl; }

// DLS-280: M5.getBoard() を wire_format.h の NK_BOARD_* にする。このアプリが載るのは AtomS3R・EchoS3R（board_M5AtomVoiceS3R）と、StackChan のビルド（DLS-281）の
// StackChan（board_M5StackChan）だけで、ほかは決めない（AtomS3R の派生 board_M5AtomS3RExt・board_M5AtomS3RCam は確かめていないので不明のまま。画面は不明を今までの出し分けにする）。
static uint8_t board_kind_of(m5::board_t board)
{
    switch (board) {
        case m5::board_t::board_M5AtomS3R:      return NK_BOARD_ATOMS3R;
        case m5::board_t::board_M5AtomVoiceS3R: return NK_BOARD_ECHOS3R;
        case m5::board_t::board_M5StackChan:    return NK_BOARD_STACKCHAN;
#if CONFIG_NK_BOARD_STOPWATCH
        // StopWatch を決めるのは StopWatch のビルドだけ（ほかのビルドは StopWatch では動かないので、今までどおり不明のまま。既定のビルドのコードを変えない）
        case m5::board_t::board_M5StopWatch:    return NK_BOARD_STOPWATCH;
#endif
        default:                                return NK_BOARD_UNKNOWN;
    }
}

#if CONFIG_NK_BOARD_STACKCHAN
// DLS-281: StackChan に ES8311 は無い（スピーカーは AW88298、マイクは ES7210。どちらも M5Unified が設定する）。I2C には触れず、読めない・書けないと返す。
// 音量は M5.Speaker のデジタルの音量だけで掛け（REG32 の鎖は使わない。voice_player.cpp の dsp_reconcile の StackChan の枝）、聞き取りもレジスタを書かないので、呼ばれない。
// I2C port1 のピンを一時的に切り替える処理（下の AtomS3R・EchoS3R の分）は、StackChan では内部バス（タッチ・IMU・電源）を巻き込むので、ここには持ち込まない。
bool nk_board_codec_read_reg(uint8_t, uint8_t *) { return false; }

bool nk_board_codec_write_reg(uint8_t, uint8_t, uint8_t *read_back, bool *wrote)
{
    if (read_back != nullptr) *read_back = 0;
    if (wrote != nullptr) *wrote = false;
    return false;
}
#else
// ES8311 の I2C アドレス（Echo Base / EchoS3R / StopWatch とも 0x18）。
// StopWatch の ES8311 は内部バス（SDA47 / SCL48）で、M5Unified の In_I2C がいつもそのピンなので、下の一時的な切り替えは何もしない。
static constexpr uint8_t kEs8311Addr = 0x18;

bool nk_board_codec_read_reg(uint8_t reg, uint8_t *value)
{
    if (value == nullptr) return false;
    m5gfx::i2c::i2c_temporary_switcher_t bus(1, s_codec_sda, s_codec_scl);
    const bool ok = m5::In_I2C.readRegister(kEs8311Addr, reg, value, 1, 100000);
    bus.restore();
    return ok;
}

bool nk_board_codec_write_reg(uint8_t reg, uint8_t value, uint8_t *read_back, bool *wrote)
{
    m5gfx::i2c::i2c_temporary_switcher_t bus(1, s_codec_sda, s_codec_scl);
    uint8_t actual = 0;
    const bool did_write = m5::In_I2C.writeRegister8(kEs8311Addr, reg, value, 100000);
    const bool did_read = did_write && m5::In_I2C.readRegister(kEs8311Addr, reg, &actual, 1, 100000);
    bus.restore();
    if (read_back != nullptr) *read_back = actual;
    if (wrote != nullptr) *wrote = did_write;
    return did_write && did_read;
}
#endif  // CONFIG_NK_BOARD_STACKCHAN

#if !CONFIG_NK_BOARD_STACKCHAN && !CONFIG_NK_BOARD_STOPWATCH
// ---- EchoS3R の判別を M5Unified に任せきりにしない ----
// M5Unified は画面が見つからず IMU も居ないとき、内部 I2C (SDA45 / SCL0) の ES8311 (0x18) が ACK を返すかを
// M5GFX のソフト I2C で見て EchoS3R (board_M5AtomVoiceS3R) と判別する。そのソフト I2C は SCL を下げた直後に SDA を
// 変える（保持は約 0.1 us 以下）が、EchoS3R の ES8311 は保持が 0.2 us 以上ないと ACK を返さない（実機の測定:
// 0.2 us 以上で 40/40、0.1 us で 4/40、0 で 0/40）。保持は CPU とバスの状態（もう片方のコアの動きでも）数十 ns 動くので、
// ほとんどの起動（実機の warm reset 約 70 回のうち 145 になったのは 3 回）で ACK を取れず StampS3Mini (155) と判別され、
// スピーカー・マイク・G41 のボタンが設定されない。
// ハードウェア I2C は保持が足りる（20/20）ので、M5.begin() の前にこちらで ES8311 のチップ ID を読み、居れば M5GFX の
// 機種を EchoS3R に決めておく。M5Unified はその機種をそのまま使い、判別の探索をしない（設定は M5Unified の EchoS3R の分）。
static bool es8311_on_internal_bus(void)
{
    if (!m5gfx::i2c::init(1, 45, 0).has_value()) return false;
    bool ok = false;
    for (int r = 0; r < 3 && !ok; ++r) {
        if (r) m5gfx::delay(3);
        const auto id1 = m5gfx::i2c::readRegister8(1, 0x18, 0xFD, 100000);  // チップ ID: 0x83 0x11
        const auto id2 = m5gfx::i2c::readRegister8(1, 0x18, 0xFE, 100000);
        ok = id1.has_value() && id2.has_value() && id1.value() == 0x83 && id2.value() == 0x11;
    }
    m5gfx::i2c::release(1);
    return ok;
}

// M5GFX の _board は protected で書く口が無い。明示的実体化は private / protected の検査を受けないので、これで書く。
// M5GFX::init_impl() は _board が決まっていれば画面の探索をせず真を返す（M5GFX 0.2.36）。
template <typename Tag, typename Tag::type Member>
struct DisplayBoardAccess { friend typename Tag::type display_board_member(Tag) { return Member; } };
struct DisplayBoardTag {
    using type = m5gfx::board_t lgfx::LGFX_Device::*;
    friend type display_board_member(DisplayBoardTag);
};
template struct DisplayBoardAccess<DisplayBoardTag, &lgfx::LGFX_Device::_board>;
#endif  // !CONFIG_NK_BOARD_STACKCHAN && !CONFIG_NK_BOARD_STOPWATCH（EchoS3R の判別。StopWatch では GPIO45 が画面の QSPI なので、I2C として触らない）

void nk_board_init(void)
{
    auto cfg = M5.config();
    cfg.internal_imu = true;
    // Grove GPIO1/2 belongs to the external IR unit, not an I2C peripheral.
    cfg.external_imu = false;
    cfg.external_rtc = false;
#if CONFIG_NK_BOARD_STACKCHAN
    // StackChan（DLS-281。CoreS3 系）: スピーカー（AW88298）もマイク（ES7210）も内蔵で、M5Unified が internal_spk / internal_mic で設定する。
    // 外付けの Echo Base も、EchoS3R の ES8311 も無いので、下の AtomS3R・EchoS3R の設定（atomic_echo・ES8311 の探索）は持ち込まない。
    cfg.internal_mic = true;
    cfg.internal_spk = true;
    constexpr auto expected_board = m5::board_t::board_M5StackChan;
    const bool es8311_internal = false;
#elif CONFIG_NK_BOARD_STOPWATCH
    // StopWatch: スピーカー（ES8311 の DAC + アンプ AW8737A）もマイク（ES8311 の ADC）も内蔵で、M5Unified が internal_spk / internal_mic で設定する
    // （I2S は BCK17 / WS15 / MCK18、スピーカーは DOUT21・I2S0、マイクは DIN16・I2S1。コーデックとアンプの電源は I/O エキスパンダ M5IOE1 の G3 / G10）。
    // 外付けの Echo Base は無いので、AtomS3R・EchoS3R の設定（atomic_echo・ES8311 の探索）は持ち込まない。
    cfg.internal_mic = true;
    cfg.internal_spk = true;
    constexpr auto expected_board = m5::board_t::board_M5StopWatch;
    const bool es8311_internal = false;
#else
    // EchoS3R (board_M5AtomVoiceS3R) の I2S ピンと ES8311 の設定は、M5Unified が internal_mic の
    // ときだけ入れる (同じ分岐で internal_imu も落とす。EchoS3R に IMU は無い)。
    // AtomS3R では internal_mic の有無で Mic / Speaker の最終設定は変わらない: M5Unified の Mic の
    // 分岐に AtomS3R 向けの case が無く、internal_mic が触る i2s_port と over_sampling は、同じ
    // M5Unified の atomic_echo の分岐が同じ値 (spk の i2s_port / 1) で上書きする。
    cfg.internal_mic = true;
    cfg.internal_spk = false;  // AtomS3R 本体はスピーカーを持たない

    // Voice Base (Atomic Echo Base) の ES8311 + NS4168 をスピーカーとして使う。
    // 収録の誘導音は PC ではなくおもちゃ側から鳴らす (DLS-008)。
    // M5Unified は AtomS3R でこの経路を I2S BCK=8 / WS=6 / DOUT=5 に割り当てる。
    // internal_imu との併用は M5Unified 側で織り込み済み (ATOMIC SPK と違い
    // atomic_echo は internal_imu を落とさない)。
    // EchoS3R では atomic_echo 自体は読まれないが、external_speaker が 0 でないことが
    // M5Unified のスピーカー設定へ入る条件 (internal_spk=false なので) になっている。外さないこと。
    cfg.external_speaker.atomic_echo = true;

    // EchoS3R は M5Unified に任せると多くの起動で取りこぼす（上の es8311_on_internal_bus の説明）。AtomS3R の内部バスには
    // ES8311 が居ないので（Echo Base のは外部バスの 38/39）ここは偽で、何も変わらない。
    const bool es8311_internal = es8311_on_internal_bus();
    if (es8311_internal) M5.Display.*display_board_member(DisplayBoardTag{}) = m5gfx::board_t::board_M5AtomVoiceS3R;
#endif

    M5.begin(cfg);

#if CONFIG_NK_BOARD_STACKCHAN || CONFIG_NK_BOARD_STOPWATCH
    // 想定の機種でなければ起動しない（StopWatch のビルドも同じ）。StackChan のアプリを別の機種（AtomS3R など）に書くと、M5Unified がその機種の設定で動き、StackChan の想定
    // （内蔵スピーカー・内部バス）とずれたまま鳴らず・設定を壊しかねない。USB の書き込み画面は、書く前に NKBOARD1 の目印でこの組み合わせを断る（app_board_kind.c）。
    if (M5.getBoard() != expected_board) {
        ESP_LOGE(kTag, "Expected board %d, detected board %d", (int)expected_board, (int)M5.getBoard());
        abort();
    }
#endif

    // 画面と IMU の有無は、機種名ではなく M5.begin() が見つけた部品で決める。
    // 画面: M5GFX が panel を見つけて init できたときだけ M5Unified は表示を登録する
    //   (getDisplayCount() > 0)。panel が無い機種は M5.Display が何も描かない null panel
    //   (幅 0) のままで、登録されない。幅と高さも見るのは、init の途中で失敗した panel を
    //   描画先にしないための念押し。
    // IMU: internal_imu が立っていても、見つからなければ isEnabled() は false のまま。
    s_has_display = M5.getDisplayCount() > 0 && M5.Display.width() > 0 && M5.Display.height() > 0;
    s_has_imu = M5.Imu.isEnabled();

    // ES8311 は AtomS3R では Echo Base 側の外部バス (38/39)、EchoS3R では内部バス (45/0)。StackChan には無い（-1）。
    const bool is_echos3r = M5.getBoard() == m5::board_t::board_M5AtomVoiceS3R;
    if (is_echos3r) {
        s_codec_sda = 45;
        s_codec_scl = 0;
    }
#if CONFIG_NK_BOARD_STACKCHAN
    s_codec_sda = -1;
    s_codec_scl = -1;
#elif CONFIG_NK_BOARD_STOPWATCH
    // StopWatch の ES8311 は内部バス（タッチ CST820・BMI270・RTC・M5PM1・M5IOE1 と同じ SDA47 / SCL48）。
    s_codec_sda = 47;
    s_codec_scl = 48;
#endif

    if (es8311_internal && !is_echos3r) {
        ESP_LOGE(kTag, "ES8311 is on SDA45/SCL0 but M5Unified chose board=%d, not the EchoS3R preset (M5GFX init changed?)",
                 (int)M5.getBoard());
    }
    s_board_kind = board_kind_of(M5.getBoard());
    ESP_LOGI(kTag, "M5 begun: board=%d kind=%d display=%d imu=%d codec I2C SDA%d/SCL%d es8311_internal=%d",
             (int)M5.getBoard(), (int)s_board_kind, (int)s_has_display, (int)s_has_imu, s_codec_sda, s_codec_scl, (int)es8311_internal);
    // IMU が無くて普通なのは EchoS3R だけ。AtomS3R 系で見つからないのは故障の疑いなので、
    // 従来 nk_imu_init() が出していたエラーをここで出す (main は IMU 無しなら nk_imu_init() を呼ばない)。
    if (!s_has_imu && !is_echos3r) {
        ESP_LOGE(kTag, "M5.Imu not enabled (board=%d)", (int)M5.getBoard());
    }

    // DLS-031: M5.Speaker の再生タスク (spk_task) の優先度を既定の 2 から 4 に上げる。
    // nk_voice タスク (優先度3・core0) より上にすることで、HTS 合成 (MLPG/Vocoder の
    // Core1 ワーカーは優先度5) で両コアが埋まっても再生タスクが飢餓しないようにする。
    // core1 の IMU サンプラ (優先度6) より下なので、収録中の IMU からは奪わない。
    // ピン等 atomic_echo の設定はここで一度 M5.begin() 済みの Speaker.config() を
    // 読み直して task_priority だけ書き換えるので壊さない。task_pinned_core は既定
    // (コア指定なし) のまま変更しない。
    // spk_task は M5.Speaker.begin() が呼ばれて初めて生成される（nk_audio_init() 内、
    // この関数より後）ため、その前に config() を書き換えておけば新しい優先度で
    // 生成される。
    auto spk_cfg = M5.Speaker.config();
    spk_cfg.task_priority = 4;
#if CONFIG_NK_BOARD_STOPWATCH
    // StopWatch: M5Unified の既定は magnification 4・ES8311 の REG32 = 0xCB（+6 dB）で、同じ音量の値が AtomS3R の旧い鎖（magnification 1・REG32 = 0xFF = +32 dB）より
    // 14 dB 小さい。REG32 は M5Unified が Speaker.begin のたびに書き直すので触らず、差の 26 dB（= 20 倍）を magnification に入れて、
    // 同じ音量の値が同じデジタルの利得になるようにする（voice_player.cpp の kStopwatchDacReg）。音量 164 以上で満点を超えて割れるのも、AtomS3R の旧い鎖と同じ。
    spk_cfg.magnification = 20;
#endif
    M5.Speaker.config(spk_cfg);

    // 起動時点ではまだ spk_task は生成されていない想定（-1 になるのが正常）。
    // 実際に生成された後の値は nk_audio_init() 完了後や発話時の [PIPELINE START]
    // ログ側で確認する。
    TaskHandle_t spk_handle = xTaskGetHandle("spk_task");
    const int spk_prio = (spk_handle != nullptr) ? (int)uxTaskPriorityGet(spk_handle) : -1;
    ESP_LOGI(kTag, "spk_task priority after config update (pre-begin, -1 = not created yet): %d", spk_prio);
}
