cmake_minimum_required(VERSION 3.16)

# 既定は AtomS3R (ESP32-S3-PICO-1-N8R8) と EchoS3R（8 MB。同じアプリ）。StackChan（16 MB）は、sdkconfig.defaults.stackchan を足して Kconfig の NK_BOARD_STACKCHAN を立てた別のビルド
# （別の SDKCONFIG・別のビルド先。手順は sdkconfig.defaults.stackchan の先頭。DLS-281）。この CMakeLists で機種により変わるのは、下の font の区画だけ（main の目印 NK_BOARD_KIND は main/CMakeLists.txt が Kconfig から決める）。
# コア（third_party/sanoTTS-jp）の NONKI_* の既定（下の foreach）は機種によらず同じ。StackChan のビルドだけは、project() の後で、コアに名前付きのフラグを足して渡す
# （nonkiTTS-dev の DLS-540。下の「StackChan だけのコアのフラグ」と cmake/nk_core_flags.cmake。DLS-283）。AtomS3R・EchoS3R の既定のビルドには、1 つも渡さない。
set(IDF_TARGET "esp32s3" CACHE STRING "IDF target" FORCE)

# ---- sanoTTS-jp（端末の日本語音声合成）----
# sanoTTS-jp のソースの置き場所。既定はリポジトリ内の写し third_party/sanoTTS-jp（DLS-151。ビルドが読むファイルだけ）。
# 手元の nonkiTTS-dev（旧 sanoTTS-jp-2）を直接使うときは -DSANOTTS_DIR=<絶対パス> を渡す（改名後の版。旧い sanoTTS-jp-2 の SAAN_ / saan_ の版では読めない）。
# 写したコミット: ab4d4be2521b68e5a05aa2531e85a498f9ad3c5c（2026-12-09。コアの歌の入口 nonki_sing_ctl、nonkiTTS-dev の DLS-542）。その前は f624d1a2b769703e1c54a4db705d917572f73982（nonkiTTS-dev の origin/main。2026-12-08 に上流のブランチ stackchan-speed から早送りで入れた。= 下の aee3d70 に、StackChan の速さと PIE の直し〔DLS-540〕を名前付きのフラグの下に足したもの。フラグを 1 つも定義しなければ aee3d70 と同じ動作で、AtomS3R・EchoS3R の既定のビルドは 1 つも渡さない。StackChan のビルドだけが、project() の後に渡す）。その前に写したのは aee3d7048632d4410e911a7fd19ce0dc2629556c（nonkiTTS-dev の origin/main。幅 256 の声と、man6qx の疑問符の区間〔mora.qext、nonki_mora_qext・NONKI_GDF_MCX〕、疑問文の上がり〔nonki_stream_set_qrise。コアの既定は無効で、このファームは nk_tts.c の qrise_apply が板の既定値（+4 半音・語尾 +7 dB）で、話す合成の区間ごとに呼ぶ。歌では呼ばない〕を含む。その前は 8085c1e1ffa00e4eb19e660b63e96efa8b42894f〔pf の声の予測器 = csrc/pred_feats.c を含む〕、さらにその前は fed12f7741fb0c42a16f76a537cee292569a0fe5、その前は sanoTTS-jp-2 の 799ebb3b952e3b1f52c55c2ee6f8d0a0b1d466f6）。写し直しは tools/sync_sanotts.py。
set(SANOTTS_DIR "${CMAKE_CURRENT_LIST_DIR}/third_party/sanoTTS-jp" CACHE PATH "sanoTTS-jp sources")
list(APPEND EXTRA_COMPONENT_DIRS "${SANOTTS_DIR}/esp32/components/nonkitts_core")

# nonkiKWS-dev d5e86cc3 (旧 stt32): components are copied with tools/sync_stt32.py.
set(NONKIKWS_DIR "${CMAKE_CURRENT_LIST_DIR}/third_party/stt32/firmware/components")
list(APPEND EXTRA_COMPONENT_DIRS "${NONKIKWS_DIR}/nonkikws" "${NONKIKWS_DIR}/nonkikws_wakehubert")
set(NONKIKWS_WAKEHUBERT_EMBED_WEIGHTS OFF CACHE BOOL "Read nonkikws weights from stt32w" FORCE)
# 既定の起動語モデルは 21 出力（17 の intent + 起動語 + 「歌って」 + 「ありがとう」 + 「物語」。nonkiKWS-dev DLS-1125 / DLS-1127 / DLS-1128 / DLS-1133）。
# モデルの置き場は data/stt32/sing/（qlayout.h と weights_partition.bin の組。WKH3。起動語は「のんきちゃん」だけ）。data/stt32/wake/ の「ずんだもん」「つくよみちゃん」の重みは
# 20 出力（物語なし。利用者の決定 2026-12-11）の WKH3 で、書き込み画面の一覧から選んで stt32w に書く（アプリは起動時に見出しの NC を読む。DLS-273）。18 出力の組（data/stt32/ の直下の qlayout.h と weights_partition.bin）は 2026-12-04 に消した。
# 公開版（nonkiai）には、この 2 つの重み（data/stt32/wake/）を入れない（利用者が 2026-12-03 に決めた。DLS-260）。公開版の起動語は「のんきちゃん」だけ。
# NK_STT32_SING は、前の既定（OFF = 18 出力）を指定された・build ディレクトリのキャッシュに残っているときに、configure で止めるために残す。ON 以外は使えない。
# ⚠️ option() は、既存の build ディレクトリのキャッシュに残った値を上書きしない。前の既定（OFF）で作った build ディレクトリは、-D NK_STT32_SING=ON を付けて configure し直すか、作り直す。
option(NK_STT32_SING "Use the 20-output nonkikws model with sing and thank_you intents (the only supported model; OFF is refused)" ON)
if(NOT NK_STT32_SING)
    message(FATAL_ERROR
        "  NK_STT32_SING=OFF（18 出力の起動語モデル）は使えなくなりました（2026-12-04。18 出力の組 data/stt32/qlayout.h・weights_partition.bin は消えました）。\n"
        "  起動語モデルは 20 出力（data/stt32/sing/）だけです。前の既定（OFF）が build ディレクトリのキャッシュに残っているだけなら、-D NK_STT32_SING=ON を付けて configure し直す（または build ディレクトリを作り直す）。")
endif()
set(NONKIKWS_WAKEHUBERT_GENERATED_DIR "${CMAKE_CURRENT_LIST_DIR}/data/stt32/sing")
# IDF otherwise builds every local component, even without a REQUIRES edge.
list(APPEND EXCLUDE_COMPONENTS word23)
# voice-hts（HTS Engine の旧い声）。今は誰も REQUIRES していない（ディレクトリは残す）。REQUIRES されていなくても components/ に
# あるので IDF が全部ビルドし、Open JTalk の同名オブジェクト 10 個（njd 系 7 本と jpcommon 3 本）が sanoTTS（nonkitts_core。改名前は saanotts_core）の
# 写しより先にリンクされていた。端末の ids が sanoTTS-jp-2 の基準と違い（フュ・クァなどのモーラ表と「！」の規則が無い写し。
# 114 文のうち 68 文で ids が違い、v5 の fy も出なかった）、ホストの試験はこの食い違いを見ていなかった。
# 外した後は build/nonkiact2_sampler.map で、この 10 個が libnonkitts_core.a から入ることを確かめられる。
list(APPEND EXCLUDE_COMPONENTS voice-hts)

# ---- 機種の判定（StackChan のビルドか。DLS-281 / DLS-283）----
# 正本は Kconfig の NK_BOARD_STACKCHAN（main/Kconfig.projbuild。sdkconfig.defaults.stackchan が立てる）。CONFIG_NK_BOARD_STACKCHAN が CMake の変数になるのは project() の後なので、
# 下の NONKI_* の既定値（project() の前）では使えない。そこで project() の前は、SDKCONFIG と SDKCONFIG_DEFAULTS のファイルを読んで NK_BOARD_STACKCHAN（ON / OFF）を決める
# （cmake/nk_board.cmake。優先順は IDF と同じ）。project() の後で CONFIG_NK_BOARD_STACKCHAN と照らし、食い違えば止まる。project() の後は CONFIG_NK_BOARD_STACKCHAN を直接使ってよい。
include("${CMAKE_CURRENT_LIST_DIR}/cmake/nk_board.cmake")
nk_board_detect_stackchan(NK_BOARD_STACKCHAN "${CMAKE_CURRENT_LIST_DIR}")

# sanoTTS-jp-2 を AtomS3R 向けに使う構成（sano-measure の計測ビルド build_sano6 と同じ組み合わせ）。
# -D で上書きできる。コアの各フラグの意味は nonkitts_core/CMakeLists.txt を見る。
# ⚠️ フラグの名前は NONKI_*（改名前の SAAN_*）。旧い名前の -D は黙って無視される（コアも nonkiact2 も読まない）ので、下で見つけたら警告する。
# ⚠️ 既定の声は v5 の pf（案 c の予測器が GRU の形。data/sanotts/v5/female2pf-v5-int8.bin。DLS-247。pf 前の female2-v5-int8.bin は同じコアで鳴るが、予測器は従来の形）。NONKI_PHRASE_RULE_SBV2=0 / NONKI_TAIL_PAUSE=0 / NONKI_S_V=1.04f は v5 の ids と
# 長さの作り方で、旧い声 v2-excite の組（PHRASE=1 / TAIL=1 / S_V=1.0f）とは違う（data/sanotts/v5/PORTING.md §2.1・§4）。
# v2-excite の重みは 2026-12-03 に消した（使えない）。この既定値を書き換えただけでは、既存の build/CMakeCache.txt に残った値が
# 優先される（if(NOT DEFINED)）ので、-D で明示して build し直すこと。
# 旧い build ディレクトリのキャッシュに旧既定（消した v2-excite の blob のパスと PHRASE=1 / TAIL=1 / S_V=1.0f）が残っていると、上の既定値より優先され、
# 消えたパスを指して止まる。旧既定そのものの組が残っているときは、新しい既定（v5）に移す（cmake/migrate_old_defaults.cmake）。NONKI_* の既定を決める前に呼ぶ。
# NONKI_DEC_HEAD（復号器 G の頭 = hdown の出力幅・hout の入力幅。DLS-278）の既定は 256。声の重みの幅と同じでなければならず（幅 256 の声は artifacts/tts-r256/、
# 幅 512 の声は data/sanotts/v5/）、configure のたびに声の blob と照らす（cmake/check_voice_flags.py。食い違えば止まる）。起動時にも nk_tts_init が重みの形を照らす。
# 512 で組むには -DNONKI_DEC_HEAD=512 -DNK_MODEL_BIN=<絶対パス>/data/sanotts/v5/female2pf-v5-int8.bin。既存の build ディレクトリは前の値がキャッシュに残る（既定は変わらない）。
# 声・辞書・声の記録を指す変数は、改名前は SANO_MODEL_BIN / SANO_DICT_BIN / SANO_MODEL_RECORD_BIN（DLS-243 で NK_* に改名）。改名より前の
# build ディレクトリのキャッシュ（や旧い名前の -D）に残る値は、新しい名前に引き継ぐ（nk_carry_over_legacy_sano_cache。引き継いだ回に WARNING を 1 回出す）。
# 引き継がないと、man2 を選んだ build ディレクトリや model を書かない指定（空）が、黙って既定の female2 に戻り、次の idf.py flash で声が変わる。
# 新しい名前（NK_*）が明示されていれば、そちらが勝つ。NK_MODEL_BIN を見る前（下の移行の前）に呼ぶ。
include("${CMAKE_CURRENT_LIST_DIR}/cmake/migrate_old_defaults.cmake")
nk_carry_over_legacy_sano_cache()
nk_migrate_old_voice_defaults("${CMAKE_CURRENT_LIST_DIR}")
nk_warn_legacy_saan_cache()
# 下の NONKI_* の既定は、AtomS3R・EchoS3R・StackChan で同じ（StackChan だけのフラグは、コアの CMakeLists.txt が読む変数ではなく、project() の後の target_compile_definitions で渡す。
# 下の「StackChan だけのコアのフラグ」）。ここにある変数の既定を StackChan だけ変えるときは、下の foreach の並びは触らず、foreach の後（この if(NOT DEFINED) と同じ書き方）で
# `if(NK_BOARD_STACKCHAN)` を使って足す。NK_BOARD_STACKCHAN は project() の前から使える（上の「機種の判定」）。CONFIG_NK_BOARD_STACKCHAN は使えない。
# 下の if(NOT DEFINED) は既存の build ディレクトリのキャッシュ値を上書きしないので、StackChan は別の build ディレクトリ（build_stackchan）で組む。
# （下の既定値の並びとその foreach の本文は、tools/test_pf_voice.py・test_voice_defaults_migration.py・test_voice_flags_check.py が文字として切り出して使う。形を変えない。）
foreach(_kv
        "NONKI_KANJI=1" "NONKI_ENABLE_PIE=1" "NONKI_DUALCORE=1"
        "NONKI_ARENA_BYTES=174080" "NONKI_MEM_HEAD_PF=8" "NONKI_HEAD_EXT=1"
        "NONKI_DEC_HEAD=256" "NONKI_DEC_OC=1" "NONKI_DEC_DWOC=1" "NONKI_OC_QPAR=1"
        "NONKI_G_EXCITE=1" "NONKI_FFT_TAB_RAM=1" "NONKI_EXC_TAB_RAM=1" "NONKI_OJ_PSRAM=1"
        "NONKI_PHRASE_RULE_SBV2=0" "NONKI_TAIL_PAUSE=0" "NONKI_S_V=1.04f")
    string(REGEX MATCH "^[^=]+" _k "${_kv}")
    string(REGEX REPLACE "^[^=]+=" "" _v "${_kv}")
    if(NOT DEFINED ${_k})
        set(${_k} "${_v}" CACHE STRING "sanoTTS-jp: ${_k}")
    endif()
endforeach()
# DLS-231: 写したコア（nonkiTTS-dev aee3d70）は SBV2 の句境界の規則（PHRASE_RULE_SBV2）を外した。1 を渡しても何も起きず、
# この規則を使う旧い声（v2-excite。PHRASE=1。重みは 2026-12-03 に消した）の組は学習時の ids の作り方にならないのに、
# 声とフラグの照合（語彙の行数とフラグの値だけを見る）は通ってしまう。実装の無い組を「合っている」として組まないよう、ここで止める。
if(NONKI_PHRASE_RULE_SBV2)
    message(FATAL_ERROR
        "NONKI_PHRASE_RULE_SBV2=${NONKI_PHRASE_RULE_SBV2} は使えない: 写したコア（third_party/sanoTTS-jp、nonkiTTS-dev aee3d70）は\n"
        "  SBV2 の句境界の規則を実装していない。この規則を使う旧い声（v2-excite。PHRASE=1 / TAIL=1 / S_V=1.0f。重みはリポジトリから消した）は、この写しでは学習時の読みにならない。\n"
        "  v5 の声で組む: idf.py -DNK_MODEL_BIN=${CMAKE_CURRENT_LIST_DIR}/data/sanotts/v5/female2pf-v5-int8.bin "
        "-DNONKI_PHRASE_RULE_SBV2=0 -DNONKI_TAIL_PAUSE=0 -DNONKI_S_V=1.04f reconfigure")
endif()

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(nonkiact2_sampler)
nk_board_check_after_project()   # project() の前に決めた NK_BOARD_STACKCHAN と、IDF が決めた CONFIG_NK_BOARD_STACKCHAN が食い違えば止まる
if(CONFIG_NK_BOARD_STACKCHAN)
    message(STATUS "nonkiai board: StackChan（CONFIG_NK_BOARD_STACKCHAN=y。アプリの目印は NKBOARD1stackchan）")
elseif(CONFIG_NK_BOARD_STOPWATCH)
    # StopWatch のビルド（sdkconfig.defaults.stopwatch）。PSRAM が AtomS3R と同じ Octal なので、コアの NONKI_* の既定もフラグも AtomS3R と同じ（project() の前の判定は要らない）。
    message(STATUS "nonkiai board: StopWatch（CONFIG_NK_BOARD_STOPWATCH=y。アプリの目印は NKBOARD1stopwatch）")
else()
    message(STATUS "nonkiai board: AtomS3R / EchoS3R（既定。アプリの目印は NKBOARD1atoms3r）")
endif()

# ---- StackChan だけのコアのフラグ（DLS-283。nonkiTTS-dev DLS-540。一覧と理由は cmake/nk_core_flags.cmake）----
# StackChan（Quad PSRAM・D-cache 64 KiB）は、AtomS3R と同じコアの経路のままだと合成が間に合わず声が途切れる（長文で定常 xRT 1.28〜1.37・アンダーラン 72〜76）。
# 写したコア（nonkiTTS-dev ab4d4be）は、速さと PIE の直しを名前付きのフラグの下に持つ。StackChan のビルドだけが、ここでそれを渡す。AtomS3R・EchoS3R の既定のビルドは、ここで何も渡さない
# （コアのどのフラグも未定義 = aee3d70 と同じ動作。コンパイルのコマンドも変わらない）。
# コアのフラグは PRIVATE（コアの翻訳単位だけ）。次の 3 つは、コアとつなぎ（sanotts_embed。nk_tts.c が内部 SRAM を借り、nonki_dualcore.c が実行者のタスクを作る）に同じ値で渡す:
#   NONKI_SPEC_ASYNC（option NK_TTS_SPEC_ASYNC。既定は前提が揃えば ON）・NONKI_GRU_RECURRENT_SRAM（常に）・NONKI_HOUT_QX_SCRATCH（一覧のとおり、つなぎにも）。
# 作業領域（FFT と窓 12.3 KB）は発話ごとに内部 SRAM に借りる。NK_TTS_SPEC_SRAM_OLA=ON にすると重ね合わせのリング（+12.3 KB）も借りる
# （nonkiai-stackchan-dev DLS-078: 長文の定常 68.8 → 65.3 ms、内部 SRAM の最小の空き 26 → 14 KB）。
include("${CMAKE_CURRENT_LIST_DIR}/cmake/nk_core_flags.cmake")
if(CONFIG_NK_BOARD_STACKCHAN)
    nk_stackchan_core_missing_flags(_nk_core_missing "${SANOTTS_DIR}")
    if(_nk_core_missing)
        message(FATAL_ERROR
            "  StackChan のビルドは、DLS-540 の名前付きのフラグを持つコア（nonkiTTS-dev f624d1a 以降）が要る。SANOTTS_DIR=${SANOTTS_DIR} のコアは、次の名前を知らない: ${_nk_core_missing}\n"
            "  知らないコアにフラグを渡すと、黙って無視される（声が途切れる）か、リンクで止まる（NONKI_GRU_RECURRENT_SRAM・NONKI_SPEC_ASYNC）。"
            "SANOTTS_DIR を渡さずリポジトリ内の写し（third_party/sanoTTS-jp）で組むか、f624d1a 以降の nonkiTTS-dev を指す。")
    endif()
    nk_stackchan_spec_async_blocker(_nk_spec_blocker)
    if(_nk_spec_blocker)
        set(_nk_spec_default OFF)
    else()
        set(_nk_spec_default ON)
    endif()
    # ⚠️ option() は、既存の build ディレクトリのキャッシュに残った値を上書きしない。前提が変わった（NONKI_PROFILE を足した、など）ときは、-DNK_TTS_SPEC_ASYNC=OFF を付けて configure し直す。
    option(NK_TTS_SPEC_ASYNC "Overlap the TTS spectral stage with the next chunk on core 1 (NONKI_SPEC_ASYNC; StackChan build only)" ${_nk_spec_default})
    option(NK_TTS_SPEC_SRAM_OLA "Also borrow internal SRAM for the iSTFT overlap-add ring (NK_SPEC_SRAM_OLA; needs NK_TTS_SPEC_ASYNC)" OFF)
    if(NK_TTS_SPEC_ASYNC AND _nk_spec_blocker)
        message(FATAL_ERROR "NK_TTS_SPEC_ASYNC=ON は組めない: ${_nk_spec_blocker}。-DNK_TTS_SPEC_ASYNC=OFF で組む（スペクトル側がコア 0 の中で順に走り、定常が遅くなる）。")
    endif()
    if(NK_TTS_SPEC_SRAM_OLA AND NOT NK_TTS_SPEC_ASYNC)
        message(FATAL_ERROR "NK_TTS_SPEC_SRAM_OLA=ON は NK_TTS_SPEC_ASYNC=ON のときだけ使える（借りる先は NONKI_SPEC_ASYNC の作業領域）。")
    endif()
    idf_component_get_property(_nk_core_lib nonkitts_core COMPONENT_LIB)
    idf_component_get_property(_nk_embed_lib sanotts_embed COMPONENT_LIB)
    target_compile_definitions(${_nk_core_lib} PRIVATE ${NK_STACKCHAN_CORE_FLAGS} NONKI_GRU_RECURRENT_SRAM=1)
    target_compile_definitions(${_nk_embed_lib} PRIVATE NONKI_HOUT_QX_SCRATCH=1 NONKI_GRU_RECURRENT_SRAM=1)
    if(NK_TTS_SPEC_ASYNC)
        target_compile_definitions(${_nk_core_lib} PRIVATE NONKI_SPEC_ASYNC=1)
        target_compile_definitions(${_nk_embed_lib} PRIVATE NONKI_SPEC_ASYNC=1)
        if(NK_TTS_SPEC_SRAM_OLA)
            target_compile_definitions(${_nk_embed_lib} PRIVATE NK_SPEC_SRAM_OLA=1)
        endif()
    endif()
    string(REPLACE ";" " " _nk_flag_text "${NK_STACKCHAN_CORE_FLAGS}")
    message(STATUS "nonkiTTS: StackChan のコアのフラグ: ${_nk_flag_text} NONKI_GRU_RECURRENT_SRAM=1")
    if(NK_TTS_SPEC_ASYNC)
        message(STATUS "nonkiTTS: NONKI_SPEC_ASYNC=1（スペクトル側をコア 1 で次のチャンクと重ねる。NK_SPEC_SRAM_OLA=${NK_TTS_SPEC_SRAM_OLA}）")
    elseif(_nk_spec_blocker)
        message(WARNING "nonkiTTS: NONKI_SPEC_ASYNC は入れない: ${_nk_spec_blocker}。スペクトル側がコア 0 の中で順に走るので、StackChan の定常は遅い")
    else()
        message(STATUS "nonkiTTS: NONKI_SPEC_ASYNC は入れない（NK_TTS_SPEC_ASYNC=OFF）")
    endif()
elseif(NK_TTS_SPEC_ASYNC OR NK_TTS_SPEC_SRAM_OLA)
    message(FATAL_ERROR "NK_TTS_SPEC_ASYNC / NK_TTS_SPEC_SRAM_OLA は StackChan のビルド（sdkconfig.defaults.stackchan）だけで使える。AtomS3R・EchoS3R の既定のビルドには、コアのフラグを渡さない（DLS-283）。")
endif()

# model（重み blob）と dict（漢字辞書 blob）のパーティションの中身。idf.py flash が一緒に書く（data/sanotts/README.md）。
# 別の声を書くときは -DNK_MODEL_BIN=<絶対パス>、書かないときは -DNK_MODEL_BIN= のように空を渡す。
# 既定は幅 256 の女声 pf（DLS-278。artifacts/tts-r256/female2pf-v5-r256-int8.bin。上の NONKI_DEC_HEAD の既定 256 と組）。DLS-247 からは幅 512 の
# data/sanotts/v5/female2pf-v5-int8.bin、それまでは pf 前の female2-v5-int8.bin。既存の build ディレクトリは、前の configure の値がキャッシュに残って、この既定より優先される
# （声も幅も変わらないまま書かれる）。幅 256 にするには -DNK_MODEL_BIN=<絶対パス>/artifacts/tts-r256/female2pf-v5-r256-int8.bin -DNONKI_DEC_HEAD=256 を付けるか、
# build ディレクトリを作り直す。幅 256 の男声は man6qx-v5-r256-int8.bin（疑問符の区間の qext を持つ）、幅 512 の男声は data/sanotts/v5/man2pf-v5-int8.bin。
# artifacts/tts-r256/ は公開同期の対象（tools/public_manifest.txt。DLS-279）。公開側の clone にもこの既定の重みがあるので、既定のまま configure が通る。幅 512 の重み（data/sanotts/v5/ の pf）は公開側に無い。
set(NK_MODEL_BIN "${CMAKE_CURRENT_LIST_DIR}/../artifacts/tts-r256/female2pf-v5-r256-int8.bin" CACHE FILEPATH "model パーティションに書く重み blob")
# A normal variable is deliberate: infer again on every configure, never cache
# the female record when NK_MODEL_BIN changes. An explicit -D override wins.
# v5 (data/sanotts/v5/) has no neighbouring -record.bin on purpose: a record holds the
# voice values (k / vnoise) tuned for the old v2-excite voices (removed), which v5 does not use (PORTING.md §2.3).
# Never rename a v5 blob next to an old -record.bin; it would be picked up here.
if(NOT DEFINED NK_MODEL_RECORD_BIN)
    set(NK_MODEL_RECORD_BIN "")
    if(NK_MODEL_BIN MATCHES "-int8\\.bin$")
        string(REGEX REPLACE "-int8\\.bin$" "-record.bin" _record "${NK_MODEL_BIN}")
        if(EXISTS "${_record}")
            set(NK_MODEL_RECORD_BIN "${_record}")
        endif()
    endif()
endif()
# ---- 声の blob とフラグ・幅の組の照合 ----
# v5 と、旧い声（重みの語彙 57 行の系統。v2-excite は消した）は、ids の作り方・話す速さ・間の取り方のフラグ（NONKI_PHRASE_RULE_SBV2 / NONKI_TAIL_PAUSE / NONKI_S_V）が違い、
# 食い違っても止まらずに声だけが黙って変わる（data/sanotts/v5/PORTING.md §4）。NK_MODEL_BIN も NONKI_* もキャッシュ変数なので、
# 既存の build ディレクトリでは前の値が上の既定値より優先され、片方だけ変わった組ができやすい。そこで configure のたびに組を照らし、
# 食い違えば FATAL_ERROR で止める（直し方の -D を出す）。声を書かない（NK_MODEL_BIN が空）ときは照合しない。
# 声が v5 の系統（重みの語彙 58 行以上）なら PHRASE=0 / TAIL=0 / S_V=1.04f、57 行の系統（旧い声）なら 1 / 1 / 1.0f が要る組
# （規則は cmake/check_voice_flags.py。ファームの起動時の照合 nk_flags_check.h と同じ。PHRASE=1 の組は、この写しでは上で止める）。
# 同じ呼び出しで、重みの復号器の頭の幅（decoder.hdown.weight の出力幅と decoder.hout.weight の入力幅）も NONKI_DEC_HEAD と照らす（DLS-278。起動時の照合は nk_dec_head.h）。
# 幅が違うと、コアは合成のとき NONKI_ERR_SHAPE で止まり、TTS が起動しない。
# 意図して外すときは -DNK_VOICE_FLAG_CHECK=OFF。外してもフラグの照合だけが外れ、幅の照合（--dec-head）は残る（origin/main の DLS-276 で、幅も外す案を棄却）。
# キャッシュに残って黙ったままにならないよう、外している間は configure のたびに警告する。
option(NK_VOICE_FLAG_CHECK "Check the voice blob against NONKI_PHRASE_RULE_SBV2 / NONKI_TAIL_PAUSE / NONKI_S_V / NONKI_DEC_HEAD at every configure" ON)
if(NK_MODEL_BIN AND EXISTS "${NK_MODEL_BIN}")
    if(NK_VOICE_FLAG_CHECK)
        idf_build_get_property(_nk_python PYTHON)
        foreach(_nk_flag NONKI_PHRASE_RULE_SBV2 NONKI_TAIL_PAUSE)
            if(${_nk_flag})
                set(_nk_value_${_nk_flag} 1)
            else()
                set(_nk_value_${_nk_flag} 0)
            endif()
        endforeach()
        execute_process(
            COMMAND "${_nk_python}" "${CMAKE_CURRENT_LIST_DIR}/cmake/check_voice_flags.py" "${NK_MODEL_BIN}"
                    "${_nk_value_NONKI_PHRASE_RULE_SBV2}" "${_nk_value_NONKI_TAIL_PAUSE}" "${NONKI_S_V}" "${NONKI_DEC_HEAD}"
            RESULT_VARIABLE _nk_rc OUTPUT_VARIABLE _nk_out ERROR_VARIABLE _nk_err)
        if(_nk_rc EQUAL 0)
            # 標準出力は 1 行（フラグ）+ 1 行（幅）。message() は 2 行目に "-- " を付けないので、1 行ずつ出す。
            string(STRIP "${_nk_out}" _nk_out)
            string(REPLACE "\n" ";" _nk_out_lines "${_nk_out}")
            foreach(_nk_line IN LISTS _nk_out_lines)
                message(STATUS "${_nk_line}")
            endforeach()
        else()
            # 先頭の字下げを残す（字下げの無い段落は message() がバイト数で折り返して読みにくくなる）。末尾の改行だけ除く。
            string(REGEX REPLACE "\n+$" "" _nk_err "${_nk_err}")
            message(FATAL_ERROR "${_nk_err}")
        endif()
        # 同じパスの blob が差し替わっても、次の build で configure し直して照らす。
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     "${NK_MODEL_BIN}" "${CMAKE_CURRENT_LIST_DIR}/cmake/check_voice_flags.py")
    else()
        idf_build_get_property(_nk_python PYTHON)
        execute_process(
            COMMAND "${_nk_python}" "${CMAKE_CURRENT_LIST_DIR}/cmake/check_voice_flags.py" --dec-head "${NK_MODEL_BIN}" "${NONKI_DEC_HEAD}"
            RESULT_VARIABLE _nk_rc OUTPUT_VARIABLE _nk_out ERROR_VARIABLE _nk_err)
        if(NOT _nk_rc EQUAL 0)
            string(REGEX REPLACE "\n+$" "" _nk_err "${_nk_err}")
            message(FATAL_ERROR "${_nk_err}")
        endif()
        string(STRIP "${_nk_out}" _nk_out)
        message(STATUS "${_nk_out}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
                     "${NK_MODEL_BIN}" "${CMAKE_CURRENT_LIST_DIR}/cmake/check_voice_flags.py")
        message(WARNING "NK_VOICE_FLAG_CHECK=OFF: 声の blob とフラグ（PHRASE / TAIL / S_V）の組を照合していない（復号器の頭の幅は照合した）。"
                        "食い違うと止まらずに声だけが変わる。元に戻すには -DNK_VOICE_FLAG_CHECK=ON")
    endif()
endif()
set(NK_DICT_BIN "${CMAKE_CURRENT_LIST_DIR}/data/sanotts/k1_dict_4mb.bin" CACHE FILEPATH "dict パーティションに書く辞書 blob")

function(nonki_flash_data_image partition image)
    if(NOT EXISTS "${image}")
        message(FATAL_ERROR "${partition} image is missing: ${image}")
    endif()
    partition_table_get_partition_info(_size "--partition-name ${partition}" "size")
    if(partition STREQUAL "model")
        math(EXPR _size "${_size} - 4096")
    endif()
    # esptool_py_flash_to_partition only reads the offset, not the image size.
    # Check on every full build and flash, including changed model overrides.
    add_custom_target(nonki_check_${partition} ALL
        COMMAND ${CMAKE_COMMAND} "-DIMAGE=${image}" "-DPARTITION_SIZE=${_size}"
                -P "${CMAKE_CURRENT_LIST_DIR}/cmake/check_partition_image.cmake"
        VERBATIM)
    add_dependencies(flash nonki_check_${partition})
    esptool_py_flash_to_partition(flash "${partition}" "${image}")
endfunction()

foreach(_part model dict)
    string(TOUPPER "${_part}" _up)
    if(NK_${_up}_BIN)
        nonki_flash_data_image("${_part}" "${NK_${_up}_BIN}")
    else()
        message(WARNING "NK_${_up}_BIN が未指定。idf.py flash は ${_part} パーティションを書かない（書き込み済みの板だけで動く）")
    endif()
endforeach()
# stt32w に書く起動語の重み（WKH3）。キャッシュ変数にしない（既存の build ディレクトリのキャッシュに旧い値〔18 出力の組。消した〕が残っていても、この組を書く）。
set(STT32_WEIGHTS_BIN "${NONKIKWS_WAKEHUBERT_GENERATED_DIR}/weights_partition.bin")
message(STATUS "stt32w image: ${STT32_WEIGHTS_BIN}")
nonki_flash_data_image(stt32w "${STT32_WEIGHTS_BIN}")
# 字幕の日本語フォント（nonkiai-stackchan-dev の DLS-093。DLS-281 で写した）。区画 font は StackChan の区画表（partitions_stackchan.csv、16 MB）にだけある。
# AtomS3R・EchoS3R（8 MB。partitions.csv）には font の区画が無いので書かない。
if(CONFIG_PARTITION_TABLE_CUSTOM_FILENAME STREQUAL "partitions_stackchan.csv")
    nonki_flash_data_image(font "${CMAKE_CURRENT_LIST_DIR}/data/fonts/japan_gothic_p_32.u8g2")
endif()

if(NK_MODEL_BIN AND NK_MODEL_RECORD_BIN AND EXISTS "${NK_MODEL_RECORD_BIN}")
    file(SIZE "${NK_MODEL_RECORD_BIN}" _record_size)
    if(NOT _record_size EQUAL 4096)
        message(FATAL_ERROR "Model record must be exactly 4096 bytes")
    endif()
    partition_table_get_partition_info(_model_offset "--partition-name model" "offset")
    partition_table_get_partition_info(_model_size "--partition-name model" "size")
    math(EXPR _record_offset "${_model_offset} + ${_model_size} - 4096" OUTPUT_FORMAT HEXADECIMAL)
    esptool_py_flash_target_image(flash model_record "${_record_offset}" "${NK_MODEL_RECORD_BIN}")
elseif(NK_MODEL_BIN)
    message(WARNING "Model record is absent; flash will not update voice parameters/name: ${NK_MODEL_RECORD_BIN}")
endif()
