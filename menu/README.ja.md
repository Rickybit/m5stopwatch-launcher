# menu/ の変更点

[English](README.md)

このフォルダは上流の [M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo)（MIT、`LICENSE` 参照）V1.0 に次の変更を加えたものです。上流のビルド手順は後半に残しています。

- `.github/`（上流のワークフロー）を削除しました。
- `partitions.csv` を変更しました。`ota_0` を 5 MiB（本メニュー）、アプリスロットを `ota_1` 4 MiB と `ota_2`・`ota_3` 各 2 MiB、`nvs` を `0xd20000` に 64 KiB（上流は `0x9000` に 16 KiB で、M5Burner でのメニュー更新時に消去されます）、`storage` を `0xd30000` に 2.75 MiB としています（詳細は [../docs/spec/app-manager.ja.md](../docs/spec/app-manager.ja.md)）。
- ブートローダーのメニュー復帰機能を有効にしました（ボタン A / `GPIO2` で起動時 3 秒長押しの `CONFIG_BOOTLOADER_FACTORY_RESET`、`CONFIG_BOOTLOADER_OTA_DATA_ERASE=y`、`CONFIG_BOOTLOADER_DATA_FACTORY_RESET=""`）。起動時にボタン A を 3 秒押し続けると `otadata` だけを消去し、NVS やインストール済みアプリを残したまま `ota_0` に戻ります。
- App Manager（`main/apps/app_manager/`、ランチャー項目 `Apps`）とスロット管理コード `main/apps/common/app_slots/`（公開インターフェースは `app_slots.h` で、実装はスロット、ストアと NVS 記録、HTTP、カタログ、インストールの各ファイルに分割）を追加しました。アプリストア（`../appstore/`）からスロットへのインストール、更新、再インストール、削除を行います。イメージは PSRAM にダウンロードして検証してから書き込むため、ダウンロードに失敗しても既存アプリが残ります（詳細は [../docs/spec/app-manager.ja.md](../docs/spec/app-manager.ja.md)）。
- スロット内アプリ向けのランチャー項目（`main/apps/app_slot/`）を追加し、`main/main.cpp` で登録しています。1 スロットにつき起動項目ごとに最大 4 枠を用意し、開くと NVS（名前空間 `launch`、キー `mode`）にモードを書き込んでスロットを起動します。`main/apps/app_launcher/app_launcher.cpp` は名前の空な項目（空きスロットや未使用枠）を非表示にします。
- PlatformIO のプリスクリプト `scripts/env_config.py` を追加しました。リポジトリの `.env`（`APPSTORE_URL`、`APPSTORE_TOKEN`）、ストアの公開鍵（`../appstore/store_keys.pem`）とその ID、メニューのバージョン（`MENU_VERSION`、`git describe`）とビルド番号（`MENU_BUILD`、コミット時刻）を `main/apps/common/app_slots/appstore_config.h` に書き出します。
- App Manager は公開ストアへ HTTPS（`CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS`、フル証明書バンドル。カタログ署名検証込みで約 76 KB）で接続し、カタログの ECDSA 署名を検証するとともに、そのストアから以前読んだものより古い署名付きカタログを拒否します（NVS `appslots` / `cat…`）。ストア URL は時計の Wi-Fi 設定ページ（Advanced > Custom OTA URL、NVS `wifi` / `ota_url`）から変更できます。
- 署名付きカタログで、`store_keys.pem` で署名鍵より前にある鍵を無効にできます（NVS `appslots` / `rk…`）。以後、App Manager はその鍵で署名されたカタログを拒否します。カタログが新しいメニューを告知していれば、ホームに「Menu」>「Update to <バージョン>」を出し、M5Burner での更新方法を表示します（メニュー自体は引き続き Wi-Fi では更新しません）。
- このリポジトリで追加した画面（App Manager、Setup AP、Timezone、バッジの QR コード）は MooncakeUI で描画します。`main/apps/common/pages/` と `main/apps/app_setup/timezone/` にあります。
- ランチャーのアイコンを変える「Settings > Launcher > Icons」（`main/apps/app_setup/icons/`）と、その保存と読み込み（`main/apps/common/app_icons/`）を追加しました。スマートフォン用のページは、バッジ編集のアクセスポイント（`main/hal/utils/config_ap/`）に別のページを載せて表示します。
- アイコン `main/assets/images/icon_app_manager.pam` と `icon_app_slot.pam` を生成する `tools/make_app_icons.py` を追加しました。
- 内蔵の起動項目アイコン `main/assets/images/icon_avatar.pam` と `icon_mac_pad.pam` を生成する `tools/make_icon.py` を追加しました。起動項目のアイコン指定が `avatar` と `mac_pad` のときに表示します。
- どちらのツールも `tools/pam_icon.py` を通じて PAM 形式で保存します。4 つのアイコンは `tools/asset_baker/assets.cmake` に登録してあり、ビルド時に画面用の形式へ変換されます。
- 時計が開くアクセスポイント（Wi-Fi 設定用とバッジ編集用）をパスワード保護にしました（WPA2、起動ごとにランダム生成、`main/hal/utils/setup_ap/`。上流ではパスワードなしです）。時計の画面に接続用 QR コードを表示します。また、Wi-Fi 設定済みでも「Settings > Device > Setup AP」から設定用 AP を再度開け、「OK」をタップすると保存済み Wi-Fi に再接続します。時計が Wi-Fi に接続していないときは、App Manager からも同じ画面を開けます。
- NVS に設定を書き込めないときは、ログに残して呼び出し元へ失敗を返すようにしました（`main/hal/utils/settings/`）。上流では時計が再起動します。NVS はスロットのアプリと共有しているため、アプリが使い切ることがあります。
- Wi-Fi 接続後に SNTP（`pool.ntp.org`）で時刻を合わせ、RTC へ反映します（`main/hal/hal_network.cpp`）。
- SNTP で UTC 同期する構成に合わせ、タイムゾーンの既定値を `GMT0` から `JST-9` に変更しました（`main/hal/hal_rtc.cpp`）。「Settings > Time & Date > Timezone」（`main/apps/app_setup/timezone/`）から UTC、日本、韓国、中国、シンガポール、シドニー、中央ヨーロッパ、ロンドン、米国の 4 ゾーン（夏時間ルール付き）に変更でき、NVS（`system` / `tz`）に保存されます。
- `CMakeLists.txt` の `PROJECT_VER` を `m5stopwatch-launcher` に設定しました。「Settings > Firmware」には `version.txt` にある上流のバージョンを表示します。
- `platformio.ini` から `upload_port` を外しました。ポートはコマンドラインで `pio run -t upload --upload-port <PORT>` のように指定してください。

---

## M5StopWatch-UserDemo（上流のビルド案内）

ハードウェア評価用の M5Stack StopWatch ユーザーデモです。同じファームウェアが C152 と C152-V11 のタッチコントローラーに対応し、V11 では「Settings > Diagnostics」でマルチタッチを試せます。

### ビルド手順

1. 依存コンポーネントを取得します。

```bash
python3 ./fetch_repos.py
```

2. ツールチェーンは [ESP-IDF v5.5.5](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32s3/index.html) を使用します。

3. ビルドと書き込みを実行します。

```bash
idf.py -DIDF_TARGET=esp32s3 build
idf.py flash
```

### 上流に含まれる主な取り込み

- FluidBox の組み込み: M5Stack Stopwatch 向けオープンソース流体シミュレーションデモ「FluidBox」を公開した [omiya-bonsai](https://github.com/omiya-bonsai) への謝辞とともに、[Simon J. Stuart](https://github.com/LK-Simon) が *M5StopWatch-UserDemo* へ組み込んでいます。
- 画面点灯中の電源 LED 消灯: [Simon J. Stuart](https://github.com/LK-Simon) による変更で、AMOLED 画面が点灯している間は緑色の電源インジケーター LED を消灯します。わずかな省電力に加え、不要な緑 LED の点灯を抑えます。
- PlatformIO / PIOArduino ビルド対応: [Simon J. Stuart](https://github.com/LK-Simon) による対応で、Visual Studio Code に PlatformIO または PIOArduino を導入していれば、リポジトリフォルダを開いて M5Stack StopWatch へ直接ビルド・書き込みできます。Core 6.2 以降が必要です。

PC で動かす SDL シミュレーターの手順は [simu/README.md](simu/README.md)（英語）にあります。
