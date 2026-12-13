#include "serial_say.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "serial_say_core.h"
#include "task_stack_sizes.h"
#include "voice_player.h"
#include "voice_config.h"
#include "voice_listen.h"
#include "ble_stream.h"
#include "imu_sampler.h"
#include "servo_option.h"
#include "song_store.h"
#include "nk_event_core.h"
#include "sdkconfig.h"
#if CONFIG_NK_BOARD_STOPWATCH
#include "stopwatch_ui.h"   // micmute・talk・surprise・tap・swipe・bright のコマンド。StopWatch のビルドだけ
#endif

namespace {
constexpr char kTag[] = "nk-say";

void reply(const char *message) { ESP_LOGI(kTag, "%s", message); }

void usage() {
    reply("使い方: say <文> で喋らせます。say -v <文> は ids の記号列と分かち書きも出します（UTF-8、漢字可、127 B まで）。"
          "発話ごとに [SAY] の 1 行が出ます。mode toy/plush/0/1 で切替、mode / status で状態を取得。"
          "dsp <リミッタ 0/1> <EQ 0/1> [5 kHz を削る量 0〜10 dB] で声のリミッタと EQ を入切（次の発話から効く。保存はしない）、dsp で今の設定。"
          "vol <0〜255> で声の音量を替える（保存はしない）、vol <0〜255> save で替えて NVS に保存する（次の起動から、起動のあいさつもその音量）、vol で今の音量。"
          "rate <70〜150> で声の話す速さを替える（5 刻み。100 = 1.0 倍。次の発話から効く。保存はしない）、rate で今の速さ。"
          "nvs で NVS のエントリの使用量と、保存した歌の曲の数・大きさ・曲名を出す。"
#if CONFIG_NK_BOARD_STACKCHAN
          "stop で話している発話を止める。"
#endif
#if CONFIG_NK_BOARD_STOPWATCH
          "micmute で今のマイクミュートの状態、micmute 0 / micmute 1 で切り替え（保存はしない）、micmute 0 save / micmute 1 save で切り替えて NVS に保存する（KEY B の短押しと同じ）。"
          "talk で対話を始める（KEY A の短押しと同じ）。surprise で驚きの声を 1 回話す（強い G・転がりが当たったのと同じ道）。"
          "tap で画面のタップ 1 回（音量と明るさの調整の表示を出す・閉じる）、swipe <dx> <dy> で画面のスワイプ（画素。x 右・y 下。調整の表示が出ている間だけ、上下で音量・左右で明るさ）。"
          "bright で今の画面の明るさ、bright <0〜255> で替える（下限より暗くはしない。保存はしない）、bright <0〜255> save で替えて NVS に保存する。"
#endif
          );
}

// sing32 DLS-010: 歌。曲のテキスト（かな:音名:拍）は 1 行に入りきらないので、song の行でためてから sing で歌わせる。
//   song clear        ためた曲を消す
//   song <曲の 1 行>   ためる（bpm=120 / transpose=0 / こ:G3:1 な:E4:1 … / -:R:1）
//   song              ためた大きさを出す
//   sing stop         歌っていれば止める（画面ボタンを押すのと同じ。sing32 DLS-019）
//   sing dry [移調]    合成して時間とメモリをログに出すだけ（音は鳴らさない）。移調は半音（省略すると 5）
//   sing [移調]        歌う
//   移調は、基準の声 female2pf で歌うときの値。別の声（man6qx など）には、その声の既定との差が足される（歌う前の「[SING] 歌い方の値」の行に、使った移調が出る。DLS-290）
bool handle_song(char *line) {
    size_t n = std::strlen(line);
    while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n' || line[n - 1] == ' ' || line[n - 1] == '\t')) line[--n] = '\0';
    const char *p = line;
    while (*p == ' ' || *p == '\t') ++p;
    if (std::strncmp(p, "song", 4) == 0 && (p[4] == '\0' || p[4] == ' ')) {
        p += 4; while (*p == ' ') ++p;
        if (*p == '\0') { ESP_LOGI(kTag, "[SONG] ためた曲: %u B", (unsigned)voice_player_song_bytes()); return true; }
        if (std::strcmp(p, "clear") == 0) {
            if (voice_player_song_clear()) ESP_LOGI(kTag, "[SONG] 消しました");
            else ESP_LOGW(kTag, "[SONG] 消せません（歌っている最中です）");
            return true;
        }
        if (voice_player_song_append(p)) ESP_LOGI(kTag, "[SONG] 足しました（計 %u B）", (unsigned)voice_player_song_bytes());
        else ESP_LOGW(kTag, "[SONG] 足せません（歌っている最中か、曲が長すぎます）");
        return true;
    }
    if (std::strncmp(p, "sing", 4) == 0 && (p[4] == '\0' || p[4] == ' ')) {
        p += 4; while (*p == ' ') ++p;
        if (std::strcmp(p, "stop") == 0) {
            if (voice_player_sing_stop()) ESP_LOGI(kTag, "[SING] 止めます");
            else ESP_LOGI(kTag, "[SING] 歌っていません");
            return true;
        }
        bool dry = false;
        if (std::strncmp(p, "dry", 3) == 0 && (p[3] == '\0' || p[3] == ' ')) { dry = true; p += 3; while (*p == ' ') ++p; }
        int key = 5;
        if (*p) { char *e = nullptr; const long v = std::strtol(p, &e, 10); if (!e || *e) { ESP_LOGW(kTag, "[SING] 不正な移調: %s", p); return true; } key = (int)v; }
        const nk_say_result_t r = voice_player_sing(dry, key);
        if (r == NK_SAY_OK) ESP_LOGI(kTag, "[SING] 受け付けました（%s、移調 %+d）", dry ? "dry: 音は鳴らさない" : "歌う", key);
        else ESP_LOGW(kTag, "[SING] 断りました: %s", r == NK_SAY_EMPTY ? "曲が空です（song でためてください）" : voice_player_say_result_text(r));
        return true;
    }
    return false;
}

#if CONFIG_NK_BOARD_STACKCHAN
// DLS-284（nonkiai-stackchan-dev DLS-078 の移し）: stop: 話している発話を止める（BLE の試験の発話・画面ボタン・タップが今の発話を止めるのと同じ voice_player_stop）。中断の試験用。StackChan のビルドだけ
bool handle_stop(const char *line) {
    while (*line == ' ' || *line == '\t') ++line;
    size_t n = std::strlen(line);
    while (n > 0 && (line[n - 1] == '\r' || line[n - 1] == '\n' || line[n - 1] == ' ' || line[n - 1] == '\t')) --n;
    if (n != 4 || std::strncmp(line, "stop", 4) != 0) return false;
    const bool speaking = voice_player_is_playing();
    voice_player_stop();
    ESP_LOGI(kTag, "[STOP] %s", speaking ? "止めます" : "話していません");
    return true;
}
#endif

#if CONFIG_NK_BOARD_STOPWATCH
// StopWatch のビルドだけ（ボタンを押さず・振らずに試すための入口）:
//   micmute / micmute 0 / micmute 1 / micmute 0 save / micmute 1 save  マイクミュートの状態を出す・切り替える（save で NVS に保存。KEY B の短押しと同じ）
//   talk      対話を始める（KEY A の短押しと同じ。main のループが聞きとりを頼む）
//   surprise  驚きの声を 1 回話す（強い G・転がりが当たったのと同じ道。サンプラが話す）
//   tap / swipe <dx> <dy>  画面のタップ・スワイプ（本物のタッチと同じ道。main のループが行う）
//   bright / bright <0〜255> [save]  画面の明るさを出す・替える（下限より暗くはしない）
// 語の後ろが空白か行の終わりのときだけ、その語として受ける（同じ文字で始まる別の語は受けない）。受けたら、語の後ろ（空白を飛ばした位置）を返す。
const char *match_word(const char *line, const char *word) {
    while (*line == ' ' || *line == '\t') ++line;
    const size_t n = std::strlen(word);
    if (std::strncmp(line, word, n) != 0) return nullptr;
    const char *p = line + n;
    if (*p != '\0' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') return nullptr;
    while (*p == ' ' || *p == '\t') ++p;
    return p;
}

bool handle_stopwatch(const char *line) {
    if (const char *p = match_word(line, "micmute")) {
        if (*p == '0' || *p == '1') {
            const bool muted = *p == '1';
            ++p;
            while (*p == ' ' || *p == '\t') ++p;
            nk_sw_set_mic_mute(muted, std::strncmp(p, "save", 4) == 0);
        }
        ESP_LOGI(kTag, "[MICMUTE] micmute=%d", (int)nk_sw_mic_muted());
        return true;
    }
    if (match_word(line, "talk")) {
        nk_sw_request_talk();
        ESP_LOGI(kTag, "[TALK] 対話を始める（KEY A の短押しと同じ）");
        return true;
    }
    if (match_word(line, "surprise")) {
        nk_sw_request_surprise();
        ESP_LOGI(kTag, "[SURPRISE] 驚きの声を頼んだ");
        return true;
    }
    if (match_word(line, "tap")) {
        nk_sw_request_tap();
        ESP_LOGI(kTag, "[TOUCH] タップを頼んだ");
        return true;
    }
    if (const char *p = match_word(line, "swipe")) {
        char *end = nullptr;
        const long dx = std::strtol(p, &end, 10);
        const char *q = end;
        const long dy = end != p ? std::strtol(q, &end, 10) : 0;
        if (end == p || end == q || dx < -400 || dx > 400 || dy < -400 || dy > 400) {
            ESP_LOGW(kTag, "不正な swipe: %s（swipe <dx> <dy>。それぞれ -400〜400 画素）", line);
            return true;
        }
        nk_sw_request_swipe(static_cast<int>(dx), static_cast<int>(dy));
        ESP_LOGI(kTag, "[TOUCH] スワイプ (%ld, %ld) を頼んだ", dx, dy);
        return true;
    }
    if (const char *p = match_word(line, "bright")) {
        if (*p == '\0' || *p == '\r' || *p == '\n') {
            ESP_LOGI(kTag, "[BRIGHT] 明るさ=%u", (unsigned)nk_sw_brightness());
            return true;
        }
        char *end = nullptr;
        const long value = std::strtol(p, &end, 10);
        if (end == p || value < 0 || value > 255) {
            ESP_LOGW(kTag, "不正な bright: %s（bright <0〜255> [save]）", line);
            return true;
        }
        while (*end == ' ' || *end == '\t') ++end;
        nk_sw_request_brightness(static_cast<int>(value), std::strncmp(end, "save", 4) == 0);
        return true;
    }
    return false;
}
#endif

void handle(char *line) {
#if CONFIG_NK_BOARD_STACKCHAN
    if (handle_stop(line)) return;
#endif
#if CONFIG_NK_BOARD_STOPWATCH
    if (handle_stopwatch(line)) return;
#endif
    if (handle_song(line)) return;
    const nk::SayCmd cmd = nk::parse_say_line(line);
    switch (cmd.kind) {
    case nk::kSayEmpty: return;
    case nk::kSayHelp: usage(); return;
    case nk::kSayUnknown: ESP_LOGW(kTag, "知らないコマンドです: %s", line); usage(); return;
    case nk::kSayTooLong: ESP_LOGW(kTag, "文が長すぎます（%u B まで）", (unsigned)nk::kSayTextMax); return;
    case nk::kSayInvalidMode: ESP_LOGW(kTag, "不正なモード: %s", line); return;
    case nk::kSayMode: nk_voice_config_change_listen_mode(cmd.mode); return;
    case nk::kSayStatus:
        nk::Event("status").number("mode", nk_voice_config_get_listen_mode())
            .number("ir_pin", nk_voice_config_get_ir_pin())
            .number("servo", nk_voice_config_get_servo_enabled()).boolean("servo_active", nk_servo_active())  // DLS-250: 設定とハード（PWM を出しているか）
            .text("state", nk_voice_listen_state()).text("reason", nk_voice_listen_block_reason())
            .boolean("speaking", voice_player_is_playing()).boolean("standby_wanted", nk_imu_standby_wanted()).emit();
        return;
    case nk::kSayInvalidVol: ESP_LOGW(kTag, "不正な vol: %s（vol <0〜255> [save]）", line); return;
    case nk::kSayVol:
        // 開発用。BLE の CTRL 0x14 と同じく RAM の音量を替える。保存は `vol <n> save`（音量だけを nk_voice_config_save_volume で保存する。声で音量を替えたときと同じ関数で、ほかの設定は書かない。
        // 起動時に nk_voice_config_init が読んで voice_player_set_volume に渡すので、次の起動のあいさつからその音量で鳴る）。
        if (cmd.vol_set) {
            const uint8_t volume = static_cast<uint8_t>(cmd.vol_value);
            voice_player_set_volume(volume);
            nk_voice_config_set_volume(volume);
            nk_ble_notify_voice_volume(volume);
            if (cmd.vol_save) {
                const esp_err_t save_err = nk_voice_config_save_volume();
                const int pending = voice_player_pending_volume();
                if (save_err == ESP_OK)
                    ESP_LOGI(kTag, "[VOL] 声の音量=%u（保存した）", (unsigned)volume);
                else
                    ESP_LOGW(kTag, "[VOL] 声の音量=%u（保存に失敗した: %s。RAM の音量は替えた）", (unsigned)volume, esp_err_to_name(save_err));
                if (pending >= 0)
                    ESP_LOGI(kTag, "[VOL] 今鳴る音量は %u。要求した %d は REG32 を書き直す次の発話の頭から", (unsigned)voice_player_get_volume(), pending);
                return;
            }
        }
        {
            const int pending = voice_player_pending_volume();
            if (pending >= 0)
                ESP_LOGI(kTag, "[VOL] 声の音量=%u（保存していない）。要求した %d は REG32 を書き直す次の発話の頭から（下げるのはすぐ）", (unsigned)voice_player_get_volume(), pending);
            else
                ESP_LOGI(kTag, "[VOL] 声の音量=%u（保存していない）", (unsigned)voice_player_get_volume());
        }
        return;
    case nk::kSayInvalidDsp: ESP_LOGW(kTag, "不正な dsp: %s（dsp <リミッタ 0/1> <EQ 0/1> [削る量 0〜10]）", line); return;
    case nk::kSayDsp: {
        // DLS-221: 声のリミッタ・5 kHz の EQ。BLE の CTRL 0x27 と同じ設定（RAM。保存は BLE の保存）を替えて、声に反映する。
        if (cmd.dsp_set) {
            const nk_voice_dsp_config_t now = nk_voice_config_get_dsp();
            const uint8_t cut = cmd.dsp_cut >= 0 ? static_cast<uint8_t>(cmd.dsp_cut) : now.eq_cut_db;
            if (!nk_voice_config_set_dsp(static_cast<uint8_t>(cmd.dsp_limiter), static_cast<uint8_t>(cmd.dsp_eq), cut)) return;
            voice_player_apply_dsp_config();
            nk_ble_notify_voice_dsp();
        }
        const nk_voice_dsp_config_t d = nk_voice_config_get_dsp();
        ESP_LOGI(kTag, "[DSP] リミッタ=%s EQ=%s（5 kHz を -%u dB）音量=%u（次の発話から効く。保存していない）",
                 d.limiter ? "入" : "切", d.eq ? "入" : "切", (unsigned)d.eq_cut_db, (unsigned)voice_player_get_volume());
        return;
    }
    case nk::kSayNvs: nk_song_log_nvs(); return;      // DLS-258: NVS の使用量と保存した歌の曲
    case nk::kSayInvalidRate: ESP_LOGW(kTag, "不正な rate: %s（rate <70〜150 の 5 刻み。100 = 1.0 倍>）", line); return;
    case nk::kSayRate: {
        // DLS-223: 声の話す速さ。BLE の CTRL 0x28 と同じ設定（RAM。保存は BLE の保存）を替えて、声へ反映する。
        if (cmd.rate_set) {
            if (!nk_voice_config_set_rate_x100(static_cast<uint8_t>(cmd.rate_value))) return;
            voice_player_apply_rate_config();
            nk_ble_notify_voice_rate();
        }
        const unsigned rate = nk_voice_config_get_rate_x100();
        ESP_LOGI(kTag, "[RATE] 話す速さ=%u.%02u 倍（x100 で %u。次の発話から効く。保存していない）", rate / 100, rate % 100, rate);
        return;
    }
    case nk::kSaySay: break;
    }
    const nk_say_result_t r = voice_player_say_diag(cmd.text, cmd.verbose);
    if (r == NK_SAY_OK) ESP_LOGI(kTag, "[SAY] 受け付けました%s: 「%s」", cmd.verbose ? "（-v）" : "", cmd.text);
    else ESP_LOGW(kTag, "[SAY] 断りました: %s", voice_player_say_result_text(r));
}

void task(void *) {
    char line[nk::kSayLineMax + 1];
    size_t n = 0;
    bool overflow = false;
    for (;;) {
        uint8_t buffer[64];
        const int got = usb_serial_jtag_read_bytes(buffer, sizeof(buffer), pdMS_TO_TICKS(200));
        for (int i = 0; i < got; ++i) {
            const char c = (char)buffer[i];
            if (c == '\n' || c == '\r') {
                if (overflow) { ESP_LOGW(kTag, "行が長すぎるため捨てました（%u B まで）", (unsigned)nk::kSayLineMax); }
                else if (n > 0) { line[n] = '\0'; handle(line); }
                n = 0; overflow = false;
            } else if (n < nk::kSayLineMax) {
                line[n++] = c;
            } else {
                overflow = true;
            }
        }
    }
}
} // namespace

esp_err_t nk_serial_say_init(void) {
    usb_serial_jtag_driver_config_t config = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    // 既定の 256 B では長い行（漢字 127 B = 約 380 B）が欠ける。
    config.rx_buffer_size = 1024;
    esp_err_t err = usb_serial_jtag_driver_install(&config);
    if (err != ESP_OK) { ESP_LOGE(kTag, "usb_serial_jtag_driver_install: %s", esp_err_to_name(err)); return err; }
    if (xTaskCreate(task, "nk_serial", nk::kSerialSayStackBytes, nullptr, 1, nullptr) != pdPASS) return ESP_ERR_NO_MEM;
    ESP_LOGI(kTag, "シリアル入力を開始: say <文> / say -v <文> / help");
    return ESP_OK;
}
