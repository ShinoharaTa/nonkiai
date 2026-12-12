// DLS-250: サーボ（Grove GPIO2 の SG90）のオプション。LEDC の駆動・動きの状態機械・付け外しの順序は components/sg90_servo にあり、
// ここは「設定に合わせて付け外しする」「25 ms ごとに話しているか・顔の瞬きが始まったかを見て動かす」「設定の画面から試しに動かす入口（nk_servo_goto）」
// 「瞬きに合わせて動く設定を動きの状態へ写す入口（nk_servo_apply_blink_config）」だけを持つ（DLS-251 / DLS-253 / DLS-254）。
// 動きの規則は部品側（ホスト試験は tools/test_servo_motion.py）、ここの接着は tools/test_servo_option.py が FreeRTOS の stub で動かす。
#include "servo_option.h"

// DLS-284: CONFIG_NK_BOARD_STACKCHAN。ホスト試験（tools/test_servo_option.py）は sdkconfig.h を持たない（未定義 = SG90 のコードを動かす既定のビルドの枝）ので、あるときだけ読む
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif

#if CONFIG_NK_BOARD_STACKCHAN || CONFIG_NK_BOARD_STOPWATCH
// StopWatch のビルドもこの枝: StopWatch の GPIO2 はボタン KEY A（押すと GND に落ちる入力）なので、SG90 の LEDC を出すと、ボタンが効かなくなるうえ、押した時に出力を GND へ短絡する。
// 設定の画面の「サーボで動く」のスイッチは保存されるだけで、何も動かさない。以下は StackChan の説明。
// DLS-284（nonkiai-stackchan-dev の servo_option.cpp と同じ）: StackChan に SG90 は付いていない。Grove の GPIO2 は StackChan の外付け I2C（Port A）の SDA なので、
// SG90 の LEDC（sg90_servo）がその線を奪わないよう、PWM は出さない（付け外しも、動きのタスクも作らない）。
// 設定の画面の「サーボで動く」のスイッチ（nk_voice_config_get_servo_enabled。CTRL 0x29 / STATUS 0xA0）は、StackChan では首（stackchan_head.cpp）の入り切りに使う。
// 首のタスクが毎周期その設定を読むので、ここですることは無い（SG90 のための排他の判定も要らない: StackChan は外付け IR を初期化しない）。
esp_err_t nk_servo_apply_config(void) { return ESP_OK; }
void nk_servo_apply_blink_config(void) {}
bool nk_servo_enable_blocked(void) { return false; }
bool nk_servo_active(void) { return false; }
bool nk_servo_goto(uint8_t) { return false; }
#else

#include "blink_schedule.h"
#include "direction_ir.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sg90_ctl.h"
#include "sg90_servo.h"
#include "task_stack_sizes.h"
#include "voice_config.h"
#include "voice_player.h"

namespace {

const char *const kTag = "nk-servo";

// 低優先度（serial 1 の次。IR worker 2・声の合成 3・再生タスク 4・sampler 6 のどれにも負ける）。25 ms ごとに数 µs しか使わず、
// 声の合成が両コアを埋めている間は止まって見えることがある（LEDC は最後の角度を出し続けるので、害はない）。滑らかさが足りなければ
// ここを上げる。tick の周期は vTaskDelay（遅れを取り戻して連続で動かさない。遅れた分は止まって見えるだけ）。
constexpr UBaseType_t kTaskPriority = 1;

// 初めて使うときに作る（最初の呼び出しは起動時の nk_voice_config_load で、BLE の書き込みより前）。関数内の static の初期化は C++ が排他する。
struct State {
    StaticSemaphore_t lock_storage;
    SemaphoreHandle_t lock;
    sg90_ctl_t ctl;
    TaskHandle_t task = nullptr;
    bool move_error_logged = false;
    State();
};

constexpr int kAttachBusy = -2;   // 外付け IR が GPIO2 を持っているので付けない（sg90_ctl_set_enabled の戻り値）
int hw_attach(uint8_t initial_deg);
void hw_move(uint8_t deg);
void hw_detach(void);
bool hw_blink_toward_max(void);
const sg90_hw_ops_t kOps = {hw_attach, hw_move, hw_detach, hw_blink_toward_max};

State::State() : lock(xSemaphoreCreateMutexStatic(&lock_storage))
{
    sg90_ctl_init(&ctl, &kOps);
}

State &state()
{
    static State s;
    return s;
}

int hw_attach(uint8_t initial_deg)
{
    state().move_error_logged = false;
    // LEDC をつなぐ前に GPIO2 の持ち主を取る。外付け IR が送信中・順番待ち（受け付けた時から最後の LOW まで持つ）なら取れない = つながない。
    // 判定と接続の間に隙間が無い（外付けの要求は、サーボが持った後は受け付けられず、先に受け付けていれば取れない）。
    if (!nk_ir_grove_acquire_for_servo()) {
        ESP_LOGW(kTag, "外付けIRの送信中のため、サーボを付けられない（送信が終わってからもう一度）");
        return kAttachBusy;
    }
    const sg90_servo_config_t cfg = SG90_SERVO_CONFIG_DEFAULT();
    const esp_err_t err = sg90_servo_init(&cfg, initial_deg);
    if (err != ESP_OK) {
        ESP_LOGW(kTag, "サーボを付けられなかった: %s", esp_err_to_name(err));
        nk_ir_grove_release_from_servo();   // 持ち主を空ける（途中でパッドに触れたかもしれないので、RMT がつなぎ直す印も立つ）
        return -1;
    }
    return 0;
}

void hw_move(uint8_t deg)
{
    const esp_err_t err = sg90_servo_set_angle(deg);
    State &s = state();
    if (err != ESP_OK && !s.move_error_logged) {   // 毎 tick の同じ失敗でログを埋めない
        s.move_error_logged = true;
        ESP_LOGW(kTag, "サーボの角度を替えられなかった: %s", esp_err_to_name(err));
    }
}

void hw_detach(void)
{
    sg90_servo_deinit();
    // GPIO2 の持ち主を空け、外付け IR に渡す。RMT（外付けのチャネル）の配線は LEDC に上書きされていたので、次に外付けへ送るとき worker がつなぎ直す。
    nk_ir_grove_release_from_servo();
}

// 瞬きで動く向き（DLS-251）。乱数 1 bit。sg90_ctl_tick が、瞬きを見た tick にだけ呼ぶ。
bool hw_blink_toward_max(void)
{
    return (esp_random() & 1u) != 0;
}

void servo_task(void *)
{
    State &s = state();
    for (;;) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        const bool attached = sg90_ctl_attached(&s.ctl);
        xSemaphoreGive(s.lock);
        if (!attached) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);   // 付くまで眠る（無効の間は CPU を使わない）。付けた側が起こす
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(SG90_MOTION_TICK_MS));
        // 話しているか・顔の瞬きの通し番号・その瞬きが今も続いているかは、排他の外で読む（M5 の再生状態や、main の周期が書く atomic の読み取りに、
        // この排他を持ち込まない）。番号は main の周期が瞬きを始めるたびに 1 進む（blink_schedule.h）。増えていて、その瞬きが今も続いていれば
        // sg90_ctl_tick が 1 回だけ動かす。このタスクが遅れて目が開いた後・その間に寝た・タップされたときは、動かさずに捨てる（DLS-251）。
        // 続いているかは、番号を読んだ後に読む（順序が逆だと、その間に始まった瞬きを捨てる）
        const bool speaking = voice_player_is_playing();
        const uint32_t blink_seq = nk_blink_count();
        const bool blink_live = nk_blink_in_progress(blink_seq);
        xSemaphoreTake(s.lock, portMAX_DELAY);
        sg90_ctl_tick(&s.ctl, speaking, blink_seq, blink_live);   // この間に無効にされていたら何もしない（付いているときだけ動く）
        xSemaphoreGive(s.lock);
    }
}

// 瞬きに合わせて動く設定（DLS-254）を動きの状態へ写す。排他（s.lock）を持っている間に呼ぶ（設定を読むのも書くのも排他の中）。ハードには触れない。
void sync_blink_locked(State &s)
{
    sg90_ctl_set_blink_enabled(&s.ctl, nk_voice_config_get_servo_blink() != 0);
}

} // namespace

esp_err_t nk_servo_apply_config(void)
{
    State &s = state();
    const bool want = nk_voice_config_get_servo_enabled() != 0;
    esp_err_t err = ESP_OK;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    sync_blink_locked(s);   // 付ける前に揃える（付けた後の最初の周期から、設定どおりに動く）
    if (!want) {
        sg90_ctl_set_enabled(&s.ctl, false);   // 付いていなければ何もしない（GPIO2 に触れない）
    } else if (!sg90_ctl_attached(&s.ctl)) {
        if (s.task == nullptr &&
            xTaskCreate(servo_task, "nk_servo", nk::kServoStackBytes, nullptr, kTaskPriority, &s.task) != pdPASS) {
            s.task = nullptr;
            err = ESP_ERR_NO_MEM;
            ESP_LOGE(kTag, "サーボの動きのタスクを作れなかった。無効のまま");
        }
        if (err == ESP_OK) {
            const int rc = sg90_ctl_set_enabled(&s.ctl, true);
            if (rc == kAttachBusy) err = ESP_ERR_INVALID_STATE;   // 外付け IR が GPIO2 を持っている。無効のまま
            else if (rc != 0) err = ESP_FAIL;
        }
        if (err == ESP_OK) xTaskNotifyGive(s.task);   // 寝ているタスクを起こす（まだ走り出していなくても、通知は残る）
    }
    xSemaphoreGive(s.lock);
    return err;
}

void nk_servo_apply_blink_config(void)
{
    State &s = state();
    xSemaphoreTake(s.lock, portMAX_DELAY);
    sync_blink_locked(s);   // ハードにも付け外しにも触れない（付いていなくても持つ）
    xSemaphoreGive(s.lock);
}

bool nk_servo_enable_blocked(void)
{
    return nk_ir_grove_busy();
}

bool nk_servo_active(void)
{
    State &s = state();
    xSemaphoreTake(s.lock, portMAX_DELAY);
    const bool active = sg90_ctl_attached(&s.ctl);
    xSemaphoreGive(s.lock);
    return active;
}

bool nk_servo_goto(uint8_t deg)
{
    State &s = state();
    xSemaphoreTake(s.lock, portMAX_DELAY);
    const bool accepted = sg90_ctl_goto(&s.ctl, deg);   // 付いていなければ・範囲外なら何もしない。通っても、角度を書き出すのは次の周期（servo_task）
    xSemaphoreGive(s.lock);
    return accepted;
}
#endif  // CONFIG_NK_BOARD_STACKCHAN || CONFIG_NK_BOARD_STOPWATCH
