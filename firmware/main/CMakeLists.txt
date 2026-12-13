# StackChan のビルド（Kconfig の NK_BOARD_STACKCHAN。DLS-281）だけが持つ機能のソース（DLS-284）: 字幕（subtitle.cpp）と首・頭のタッチ（stackchan_head.cpp）。
# 既定のビルド（AtomS3R・EchoS3R）はソースごと入れない（呼び出し側も `#if CONFIG_NK_BOARD_STACKCHAN` の中だけ）ので、リンクマップに記号が出ない。
set(NK_STACKCHAN_ONLY_SRCS "")
if(CONFIG_NK_BOARD_STACKCHAN)
    list(APPEND NK_STACKCHAN_ONLY_SRCS "subtitle.cpp" "stackchan_head.cpp")
endif()

# StopWatch のビルド（Kconfig の NK_BOARD_STOPWATCH）だけが持つ機能のソース: 画面の向き（本体の傾きに合わせて絵を回す）・マイクミュート・円形の画面の印と起動画面・ボタンの操作の受け渡し・画面のタッチでの音量と明るさの調整（stopwatch_ui.cpp）。
# 強い G・転がりの検出と驚きの声（stopwatch_surprise.h）はヘッダだけで、サンプラ（imu_sampler.cpp）が StopWatch のビルドのときだけ読む。
# ほかのビルドはソースごと入れない（呼び出し側も `#if CONFIG_NK_BOARD_STOPWATCH` の中だけ）。
set(NK_STOPWATCH_ONLY_SRCS "")
if(CONFIG_NK_BOARD_STOPWATCH)
    list(APPEND NK_STOPWATCH_ONLY_SRCS "stopwatch_ui.cpp")
endif()

idf_component_register(
    SRCS
        "main.cpp"
        "display_orb.cpp"
        "board.cpp"
        "imu_sampler.cpp"
        "audio_cue.cpp"
        "ble_stream.cpp"
        "model_writer.cpp"
        "serial_say.cpp"
        "device_clock.cpp"
        "device_weather.cpp"
        "direction_ir.cpp"
        "blink_schedule.cpp"
        "servo_option.cpp"
        "gesture_shadow.cpp"
        "gesture_shadow_window.cpp"
        "gesture_svm.cpp"
        "madgwick_ahrs.cpp"
        "../third_party/Fusion/FusionAhrs.c"
        "motion_detector.cpp"
        "motion_interaction.cpp"
        "voice_player.cpp"
        "voice_listen.cpp"
        "voice_config.cpp"
        "song_store.cpp"
        "app_stt32_layout.c"
        "app_board_kind.c"
        ${NK_STACKCHAN_ONLY_SRCS}
        ${NK_STOPWATCH_ONLY_SRCS}
    INCLUDE_DIRS "." "../third_party/Fusion"
    REQUIRES
        bt
        esp_timer
        esp_driver_rmt
        esp_driver_gpio
        esp_driver_uart
        sg90_servo
        nvs_flash
        m5stack__m5unified
        json
        sanotts_embed
        esp_partition
        esp_app_format
        esp_driver_usb_serial_jtag
        mbedtls
        nonkikws
        nonkikws_wakehubert
    # DLS-258: 起動語の「歌って」で歌う、本体に入れる 3 曲（ID 0〜2 の順。NUL 終端のテキストとして埋め込み、song_store.cpp が
    # _binary_<ファイル名の英数字以外を _ に替えたもの>_start で読む。出どころは firmware/data/songs/README.md）。
    EMBED_TXTFILES
        "../data/songs/S01_jingle_bells_ja.txt"
        "../data/songs/S02_donguri_korokoro.txt"
        "../data/songs/S03_haru_yo_koi.txt"
        "../data/songs/E01_jingle_bells_en.txt"
        "../data/songs/E02_twinkle_twinkle_en.txt"
        "../data/songs/E03_mary_had_a_little_lamb_en.txt"
)

# Match FusionMath inline normalization in the public wrapper header.
target_compile_definitions(${COMPONENT_LIB} PUBLIC FUSION_USE_NORMAL_SQRT)

# 起動語の重み（stt32w の WKH3）の layout_id の目印 NKSTT32L（app_stt32_layout.c。DLS-229）。値は nonkiKWS-dev の生成物 qlayout.h の NONKIKWS_WH_LAYOUT_ID / STT32_WH_LAYOUT_ID
# （nonkikws_wakehubert が起動時に、stt32w の重みの見出しの layout_id と照らす値。同じ NONKIKWS_WAKEHUBERT_GENERATED_DIR の同じファイルを読む）。
# qlayout.h は static の配列を持つので main の翻訳単位に #include せず、ここで読んで渡す（nonkikws_wakehubert/CMakeLists.txt が WH_NC を読むのと同じ）。
# 読めなければ configure が FATAL_ERROR で止まる。qlayout.h が替わったら configure し直し、目印も替わる。
include("${CMAKE_CURRENT_LIST_DIR}/../cmake/stt32_layout_id.cmake")
if(NOT DEFINED NONKIKWS_WAKEHUBERT_GENERATED_DIR)
    message(FATAL_ERROR "main: NONKIKWS_WAKEHUBERT_GENERATED_DIR is not defined (firmware/CMakeLists.txt sets it); "
                        "cannot read NONKIKWS_WH_LAYOUT_ID / STT32_WH_LAYOUT_ID from qlayout.h for the NKSTT32L marker.")
endif()
nk_stt32_layout_id("${NONKIKWS_WAKEHUBERT_GENERATED_DIR}/qlayout.h" NK_STT32_LAYOUT_ID_HEX)
message(STATUS "stt32 layout_id (app marker NKSTT32L): ${NK_STT32_LAYOUT_ID_HEX}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE NK_STT32_LAYOUT_ID_HEX=${NK_STT32_LAYOUT_ID_HEX})
# include() した stt32_layout_id.cmake は CMake が自分で configure の依存に入れる（ここにも書くと ninja が「multiple rules」で止まる）。
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NONKIKWS_WAKEHUBERT_GENERATED_DIR}/qlayout.h")
# 参照されない目印もリンカの節の削除で落とさない（ESP-IDF のカスタムアプリ記述。sanotts_embed の nk_app_model_flags と同じ）。
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u nk_app_stt32_layout")

# 読める重みの形式の目印 NKSTT32WKH3（app_stt32_layout.c。DLS-268）。WKH2 までしか読めない前のアプリは NKSTT32L を同じ値で持つので、NKSTT32L だけでは
# 「WKH3 の重みを書いてよいアプリ」か決まらない。この目印が、WKH3 を読めることを表す（書き込み画面と中継サーバが読む）。
# 写した nonkikws_wakehubert（third_party/stt32）が WKH3 を読めるときだけ出す: wh_parse_image が magic "WKH3" を受けることを、写しの wakehubert.cpp で確かめ、
# 無ければ configure が止まる（読めない写しのまま目印だけが出ると、書き込み画面が WKH3 の重みを書かせ、端末は開かず聞き取りが始まらない）。
set(NK_STT32_WAKEHUBERT_CPP "${CMAKE_CURRENT_LIST_DIR}/../third_party/stt32/firmware/components/nonkikws_wakehubert/wakehubert.cpp")
file(STRINGS "${NK_STT32_WAKEHUBERT_CPP}" NK_STT32_WKH3_LINES REGEX "memcmp\\(b, \"WKH3\", 4\\) [!=]= 0")
if(NOT NK_STT32_WKH3_LINES)
    message(FATAL_ERROR "main: ${NK_STT32_WAKEHUBERT_CPP} does not accept the WKH3 weights image (no memcmp(b, \"WKH3\", 4) in wh_parse_image), "
                        "so the app marker NKSTT32WKH3 would be wrong. Sync nonkiKWS-dev ea9c9e34 or later (tools/sync_stt32.py).")
endif()
message(STATUS "stt32 weights image format (app marker NKSTT32WKH3): WKH3")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NK_STT32_WAKEHUBERT_CPP}")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u nk_app_stt32_wake_format")

# 可変 intent 数（NC）対応の目印 NKSTT32V<enc>,<min>,<max>,<app_intents>（app_stt32_layout.c。DLS-273）。
# 写しの nonkikws_wakehubert.h / nonkikws.h / nonkikws_intents.h から構造版・対応 NC 範囲・アプリ対応 intent 数を読み、
# 欠けていれば（可変 NC 未対応の旧写しなら）configure を止める。
set(NK_STT32_WAKEHUBERT_H "${CMAKE_CURRENT_LIST_DIR}/../third_party/stt32/firmware/components/nonkikws_wakehubert/include/nonkikws_wakehubert.h")
set(NK_STT32_NONKIKWS_H "${CMAKE_CURRENT_LIST_DIR}/../third_party/stt32/firmware/components/nonkikws/include/nonkikws.h")
set(NK_STT32_INTENTS_H "${CMAKE_CURRENT_LIST_DIR}/../third_party/stt32/firmware/components/nonkikws/include/nonkikws_intents.h")
file(STRINGS "${NK_STT32_WAKEHUBERT_H}" NK_STT32_ENC_LINES REGEX "^#define NONKIKWS_WH_ENCODER_LAYOUT_VERSION [0-9]+")
file(STRINGS "${NK_STT32_WAKEHUBERT_H}" NK_STT32_MIN_LINES REGEX "^#define NONKIKWS_WH_MIN_CLASSES [0-9]+")
file(STRINGS "${NK_STT32_WAKEHUBERT_H}" NK_STT32_MAX_REF_LINES REGEX "^#define NONKIKWS_WH_MAX_CLASSES ")
file(STRINGS "${NK_STT32_NONKIKWS_H}" NK_STT32_MAX_LINES REGEX "^#define NONKIKWS_MAX_CLASSES [0-9]+")
file(STRINGS "${NK_STT32_INTENTS_H}" NK_STT32_INTENT_LINES REGEX "NONKIKWS_INTENT_COUNT = [0-9]+")
if(NOT NK_STT32_ENC_LINES OR NOT NK_STT32_MIN_LINES OR NOT NK_STT32_MAX_REF_LINES OR NOT NK_STT32_MAX_LINES OR NOT NK_STT32_INTENT_LINES)
    message(FATAL_ERROR "main: nonkikws headers do not expose variable-NC constants (NONKIKWS_WH_ENCODER_LAYOUT_VERSION / MIN_CLASSES / MAX_CLASSES / INTENT_COUNT). "
                        "Sync nonkiKWS-dev 03f058d8 or later (tools/sync_stt32.py).")
endif()
string(REGEX MATCH "[0-9]+" NK_STT32_VAR_NC_ENC "${NK_STT32_ENC_LINES}")
string(REGEX MATCH "[0-9]+" NK_STT32_VAR_NC_MIN "${NK_STT32_MIN_LINES}")
if(NK_STT32_MAX_REF_LINES MATCHES "NONKIKWS_MAX_CLASSES")
    string(REGEX MATCH "[0-9]+" NK_STT32_VAR_NC_MAX "${NK_STT32_MAX_LINES}")
else()
    string(REGEX MATCH "[0-9]+" NK_STT32_VAR_NC_MAX "${NK_STT32_MAX_REF_LINES}")
endif()
string(REGEX MATCH "[0-9]+" NK_STT32_APP_INTENTS "${NK_STT32_INTENT_LINES}")
message(STATUS "stt32 variable NC (app marker NKSTT32V): enc=${NK_STT32_VAR_NC_ENC} range=${NK_STT32_VAR_NC_MIN}..${NK_STT32_VAR_NC_MAX} app_intents=${NK_STT32_APP_INTENTS}")
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    NK_STT32_VAR_NC_ENC=${NK_STT32_VAR_NC_ENC}
    NK_STT32_VAR_NC_MIN=${NK_STT32_VAR_NC_MIN}
    NK_STT32_VAR_NC_MAX=${NK_STT32_VAR_NC_MAX}
    NK_STT32_APP_INTENTS=${NK_STT32_APP_INTENTS})
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NK_STT32_WAKEHUBERT_H}" "${NK_STT32_NONKIKWS_H}" "${NK_STT32_INTENTS_H}")
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u nk_app_stt32_wake_var_nc")

# アプリが想定する機種の族の目印 NKBOARD1<kind>（app_board_kind.c。DLS-280）。参照されない目印もリンカの節の削除で落とさない（上の NKSTT32* と同じ）。
# kind は app_board_kind.c の既定（atoms3r。AtomS3R と EchoS3R で同じアプリ）。StackChan のビルド（Kconfig の NK_BOARD_STACKCHAN。DLS-281）は stackchan にする。
# 書き込み画面が、書く前に別の機種向けのアプリを断るのに読む。
target_link_libraries(${COMPONENT_LIB} INTERFACE "-u nk_app_board_kind")
if(CONFIG_NK_BOARD_STACKCHAN)
    set_source_files_properties("app_board_kind.c" PROPERTIES COMPILE_DEFINITIONS "NK_BOARD_KIND=\"stackchan\"")
elseif(CONFIG_NK_BOARD_STOPWATCH)
    set_source_files_properties("app_board_kind.c" PROPERTIES COMPILE_DEFINITIONS "NK_BOARD_KIND=\"stopwatch\"")
endif()

option(NONKI_LISTEN_DIAGNOSTICS "Enable developer-only listen/PCM diagnostic CTRL" OFF)
if(NONKI_LISTEN_DIAGNOSTICS)
    set_source_files_properties("ble_stream.cpp" PROPERTIES COMPILE_DEFINITIONS NONKI_LISTEN_DIAGNOSTICS=1)
endif()
