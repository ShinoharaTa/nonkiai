// アプリのイメージが想定する機種の族の目印（DLS-280）。アプリの `.rodata_custom_desc` に NUL 終端で置く。
// 置き方は NKFLAGS1（components/sanotts_embed/nk_tts.c の nk_app_model_flags）・NKSTT32*（app_stt32_layout.c）と同じ。
//
//   "NKBOARD1" + <kind> + NUL。例: NKBOARD1atoms3r
//
// kind はこのビルドが想定する機種の族（小文字の英数字だけ、1〜32 文字）で、同じアプリが載る機種ぜんぶで同じ語になる:
//   atoms3r    AtomS3R（+ Echo Base）と EchoS3R。このリポジトリのアプリ（フラッシュ 8 MB）
//   stackchan  StackChan（フラッシュ 16 MB）。このリポジトリの StackChan のビルド（Kconfig の NK_BOARD_STACKCHAN。DLS-281・DLS-281）が、
//              firmware/main/CMakeLists.txt から -DNK_BOARD_KIND="stackchan" を渡して、同じ形（NKBOARD1stackchan）で置く
//   stopwatch  StopWatch（フラッシュ 16 MB）。StopWatch のビルド（Kconfig の NK_BOARD_STOPWATCH）が、同じく -DNK_BOARD_KIND="stopwatch" を渡して置く（NKBOARD1stopwatch）。
//              書き込み画面（webui）は StopWatch をまだ知らない（16 MB の端末を stackchan と見る）ので、このアプリは idf.py / esptool で書く
// USB の書き込み画面（webui/model-flasher-serial.js の readAppBoard・boardPair）が、書くアプリの先頭 4 KB からこれを読み、端末の機種と違う kind のアプリを消す前に断る
// （例: StackChan のアプリは、起動時に M5.getBoard() が想定と違えば abort する〔board.cpp の nk_board_init〕ので、AtomS3R に書くと起動のたびに止まり、USB で書き直すまで使えない。
// 区画表は 0x800000 までは同じ並びなので、区画の並びでは止まらない）。書くアプリにこの目印が無い（この目印が入る前のアプリ）ときは、どの機種向けか確かめられないので書かない。
// 端末の機種は、端末の実際のフラッシュの大きさ（8 MB = atoms3r・16 MB = stackchan）で決める。大きさを読めない・表に無いときだけ、端末に残るアプリのこの目印で決める。
// この目印は「アプリのイメージが想定する族」で、実機の判別ではない。実際の機種（起動時の M5.getBoard()）は BLE の STATUS 0xA5（wire_format.h の NK_STATUS_BOARD）で知らせる。
//
// 誰も参照しないので、リンカの節の削除（--gc-sections）で落ちないよう、firmware/main/CMakeLists.txt が `-u nk_app_board_kind` を渡す。
#ifndef NK_BOARD_KIND
#define NK_BOARD_KIND "atoms3r"
#endif
__attribute__((section(".rodata_custom_desc"), used))
const char nk_app_board_kind[] = "NKBOARD1" NK_BOARD_KIND;
// 画面と中継サーバの読み取り（NKBOARD1 + 小文字英数字 1〜32 文字 + NUL）に収まる長さ。既定の kind が小文字の英数字であることは tools/test_board_kind_marker.py が確かめる
// （kind を替えるビルドは、小文字の英数字だけにすること。大文字・記号の入った kind は、画面と中継サーバが「読めない目印」として、そのアプリを書く前に断る）。
_Static_assert(sizeof(nk_app_board_kind) >= 8 + 1 + 1 && sizeof(nk_app_board_kind) <= 8 + 32 + 1, "NKBOARD1 + kind (1..32 chars) + NUL");
