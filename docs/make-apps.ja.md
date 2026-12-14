# 自作ファームウェアをアプリにする

[English](make-apps.md)

StopWatch 向けに ESP-IDF や Arduino（PlatformIO）で書いたプログラムは、いくつかの決まりを守ればスロットに入れられます。ストアに公開すれば、USB につながずに時計からインストールや更新ができます。

## 流れ

1. いつもどおりビルドします（`pio run` や `idf.py build`）。
2. `appstore/publish.py` でストアに公開します。
3. 時計の「Apps」からインストールします。2 回目からは「Update to」で更新できます。

## 守ること

### 1. ランチャーに戻る処理を用意する

戻る手段がないと、そのアプリが起動し続けます。電源を入れるときにボタン A を 3 秒押せば戻れますが、毎回では不便です。ボタン操作などから次の関数を呼んでください。

```cpp
#include <stdio.h>
#include <esp_ota_ops.h>
#include <esp_system.h>

// Restarts into the menu. Returns only when that is not possible, with the reason to show.
const char* returnToMenu() {
    const esp_partition_t* menu =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_OTA_0, nullptr);
    if (menu == nullptr) return "No menu in ota_0";
    esp_err_t err = esp_ota_set_boot_partition(menu);  // verifies the image in ota_0
    if (err != ESP_OK) {
        printf("menu: ota_0 not bootable: %s\n", esp_err_to_name(err));
        return "The menu is broken: flash it again over USB";
    }
    esp_restart();
}
```

ランチャーのイメージが検証に通らないと、`esp_ota_set_boot_partition` は切り替えを拒否します。その場合は理由を画面に表示し、アプリの中にとどまってください。そのまま再起動すると、同じアプリがまた起動します。

### 2. アプリ自身で OTA 更新をしない

Arduino の `Update` や `ArduinoOTA`、ESP-IDF の `esp_ota_get_next_update_partition(NULL)` と `esp_https_ota` は、「次の」OTA パーティションに書き込みます。`ota_3` から実行すると次は `ota_0` になり、ランチャーを上書きしてしまいます。アプリの更新は App Manager に任せてください。

### 3. USB で書き込むときはスロットのアドレスに書く

`pio run -t upload` や `idf.py flash` はブートローダーとパーティションテーブルを書き込み、アプリを先頭のアプリパーティション（`ota_0`）に書き込むため、ランチャーが消えます。USB で試すときは esptool でスロットのアドレスに書き込みます（[開発中に素早く試す](#開発中に素早く試す)）。

### 4. パーティションテーブルを合わせる

- `menu/partitions.csv` のコピーを使います。PlatformIO では `board_build.partitions`、ESP-IDF では `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME` に指定します。NVS や FAT の `storage` を名前で探すコードは、この表を前提にしています。`storage` はすべてのアプリで共有します。
- ESP-IDF では `CONFIG_PARTITION_TABLE_OFFSET` を既定の `0x8000` のままにします。アプリは実行時にこの位置からパーティションテーブルを読むため、位置が違うとスロットで動かしたときに NVS などが見つかりません。

### 5. NVS には設定だけを置く

NVS（64 KiB）はランチャーとすべてのアプリで共有しています。アプリが使い切ると、ランチャーが Wi-Fi 設定やスロットの記録を保存できなくなります。

- 名前空間はアプリ固有の 15 文字以内の名前にします。
- ログや履歴のように増え続けるデータは、`storage` 上のファイルに置きます。アプリごとのフォルダを作り、`icons` と `badge` は使わないでください。ランチャーのアイコンとバッジの画像が入っています。

### 任意: 起動項目を複数にする

1 つのアプリに最大 4 つの起動項目を持たせられます。たとえば `--entry Avatar=0:avatar --entry "Mac Pad=1:mac_pad"` を付けて公開すると、ランチャーに「Avatar」と「Mac Pad」が並びます。アプリは起動時に NVS の名前空間 `launch`、キー `mode`（u8）を読み、どの項目から起動されたかを判断します。キーがなければ mode 0 です。

## 大きさの目安

| スロット | 入る大きさ |
|---|---|
| `ota_1` | 4 MiB まで |
| `ota_2`、`ota_3` | 2 MiB まで |

pioarduino 55.03.312、Arduino、M5Unified、ArduinoJson の環境で測ったイメージの大きさは次のとおりです。

| 構成 | イメージの大きさ |
|---|---|
| 画面表示、IMU、JSON | 0.64 MiB |
| + Wi-Fi、HTTP | 1.24 MiB |
| + BLE | 1.46 MiB |
| + 日本語フォント 1 サイズ（M5GFX `lgfxJapanGothic_24`） | 1.73 MiB |
| 1.9 MiB の日本語フォント（Noto Sans JP）を含む音声チャットアプリ | 3.68 MiB |

PlatformIO のサイズ検査は先頭のアプリパーティション（5 MiB）を基準にするため、2 MiB を超えても警告は出ません。どのスロットに入るかは `publish.py` が表示します。

## 公開する

```sh
# LAN の server.py に公開する（.env の APPSTORE_URL と APPSTORE_ADMIN_TOKEN を使う）
python3 appstore/publish.py <app>/.pio/build/<env>/firmware.bin --id hello --name Hello

# サーバーを通さず、ストアのフォルダに直接登録する
python3 appstore/publish.py <image> --id hello --name Hello --store ~/m5-appstore/apps
```

- ESP-IDF のプロジェクトでは、イメージは `build/<プロジェクト名>.bin` です。
- バージョンはアプリのリポジトリの `git describe` から決まります。読みやすいバージョンにするには、`git tag v1.0.0` のようにタグを付けてください。
- `--dry-run` を付けると、イメージを検証して送信内容を表示するだけで、公開はしません。
- 公開ストア（Cloudflare Pages）に載せるには、このあとストアを書き出してデプロイします（[ストアを立てる](self-host.ja.md#公開ストアcloudflare-pages)）。

オプションの一覧は [仕様の「アプリの公開」](spec/app-manager.ja.md#アプリの公開appstorepublishpy) にあります。

## 開発中に素早く試す

- Wi-Fi で試す: `publish.py` で LAN ストアに公開し、時計の「Apps」で「Reload list」を実行してから、スロットの「Update to」を選びます。
- USB で試す: esptool でスロットのアドレスに直接書き込みます。

  ```sh
  uvx esptool --chip esp32s3 --port <PORT> write-flash 0x520000 <app>/.pio/build/<env>/firmware.bin   # ota_1
  ```

  `ota_2` は `0x920000`、`ota_3` は `0xb20000` です。直接書き込んだアプリはランチャーに「App 1」などの名前で並びます。ストアで公開済みのバージョンと一致すると、公開時の名前に切り替わります。

## 公開前のチェックリスト

- [ ] ランチャーに戻る操作がある
- [ ] `Update`、`ArduinoOTA`、`esp_ota_get_next_update_partition(NULL)`、`esp_https_ota` を使っていない
- [ ] `menu/partitions.csv` を使い、パーティションテーブルの位置が `0x8000` になっている
- [ ] NVS は 15 文字以内の固有の名前空間に、設定だけを置いている
- [ ] `publish.py --dry-run` で、入るスロットを確認した
