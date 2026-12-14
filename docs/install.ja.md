# 導入と使い方

[English](install.md)

時計にランチャーを書き込み、Wi-Fi につないで、ストアからアプリを入れるまでの手順です。

## 書き込む前に

- ランチャーは M5Stack の純正ファームウェアとパーティション構成が違います。初めて書き込むときは時計のフラッシュの一部を消すので、Wi-Fi 設定、Bluetooth のペアリング情報、バッジの画像が消えます。
- 純正ファームウェアにはいつでも戻せます（[純正ファームウェアに戻す](#純正ファームウェアに戻す)）。

## 1. ランチャーを書き込む

### M5Burner で書き込む

M5Burner での配布を準備しています。公開されたら、次の手順で書き込めます。

1. Chrome か Edge で [M5Burner の Web 版](https://burner.m5stack.com) を開き、デバイスに StopWatch を選びます。
2. 「m5stopwatch-launcher」を選びます。
3. 初めて書き込むときは「Erase whole flash before burning」をオンにして書き込みます。

2 回目以降にランチャーを更新するときは、このチェックをオフにしてください。入れたアプリ、Wi-Fi 設定、アプリが保存した設定が残ります。

### USB で書き込む

[PlatformIO](https://platformio.org/)（`pio`）と、esptool を動かすための [uv](https://docs.astral.sh/uv/)（`uvx`）を使います。`<PORT>` には時計の USB シリアルポート（macOS なら `/dev/cu.usbmodem1101` など）を指定します。

```sh
# 任意: 先にフラッシュ全体をバックアップする
uvx esptool --chip esp32s3 --port <PORT> read-flash 0 0x1000000 backup.bin
# 初回のみ: スロット、NVS、storage（0x520000〜0xff0000）を消す
uvx esptool --chip esp32s3 --port <PORT> erase-region 0x520000 0xad0000
# ブートローダー、パーティションテーブル、ランチャーを書き込む
pio run -d menu -t upload --upload-port <PORT>
```

2 回目以降は最後の `pio run` だけを実行します。スロットのアプリと設定は残ります。

古いランチャー（NVS が `0x9000` にある版）から移行する場合は、[仕様の「既存ウォッチからの移行」](spec/app-manager.ja.md#既存ウォッチからの移行) を参照してください。

## 2. Wi-Fi につなぐ

1. ランチャーの「Apps」を開き、「Browse apps」、「Set up Wi-Fi」の順に選びます。時計が設定用のアクセスポイントを開き、画面に QR コード、パスワード、`192.168.4.1` を表示します。
2. スマートフォンのカメラで QR コードを読み取り、アクセスポイントに接続します。
3. ブラウザで `192.168.4.1` を開き、家の Wi-Fi を選んで保存します。
4. 時計の「OK」をタップします。アクセスポイントが閉じ、保存した Wi-Fi に接続します。数秒待ってから画面をタップすると、アプリの一覧が表示されます。

「Settings > Device > Setup AP」でも同じアクセスポイントを開けます。あとから設定を変えるときや、「Apps」に `Store not set` と表示されるときに使います。

## 3. アプリを入れる

ランチャーではボタン A（黄色）で前の項目、ボタン B（青）で次の項目に移り、タップで項目を開きます。時計の画面からランチャーに戻るには、A と B を同時に長押しします。

1. ランチャーで「Apps」を開きます。
2. 「Store」の「Browse apps」を選ぶと、ストアのアプリ一覧が表示されます。
3. アプリを選び、入れるバージョンを選ぶと、インストールが始まります。空きスロットがない場合は、どのアプリと入れ替えるかを選びます。
4. インストールが終わると、アプリがランチャーの一覧に並びます。選ぶと、そのアプリで時計が起動し直します。

App Manager の画面では、A と B を同時に長押しすると 1 つ前の画面に戻ります。

### 更新と削除

「Apps」の「App slots」でスロットを選ぶと、次の項目が表示されます。

| 項目 | 動作 |
|---|---|
| `Open <名前>` | アプリを起動します |
| `Update to <バージョン>` | ストアにある新しいバージョンに更新します。「Browse apps」か「Reload list」でストアの一覧を読み込んだあとに表示されます |
| `Reinstall <バージョン>` | 同じバージョンを入れ直します |
| `Other versions` | 別のバージョンを選んで入れます |
| `Delete` | スロットからアプリを消します。ストア側は変わりません |

### アプリからランチャーに戻る

- アプリにランチャーへ戻る操作があれば、それを使います。操作はアプリごとに違います。
- 戻る操作がないアプリや、動かなくなったアプリからは、電源を入れるときかリセットするときに、ボタン A を 3 秒押し続けます。起動先の記録だけが消え、ランチャーが起動します。入れたアプリや設定は消えません。

## ランチャーを更新する

新しいランチャーが公開されると、ストアの一覧を読み込んだあとに「Apps」のホームの「Menu」に `Update to <バージョン>` が表示されます。選ぶと、M5Burner での書き込み方が表示されます。

ランチャー自体は Wi-Fi では更新しません。M5Burner で「Erase whole flash before burning」をオフにして書き込みます。入れたアプリと設定は残ります。

## 使うストアを切り替える

最初はランチャーのビルド時に組み込んだストアを使います（M5Burner 版は公開ストア `https://m5stopwatch-launcher.pages.dev`）。自分のストアを使うときは、時計で「Settings > Device > Setup AP」を開き、設定ページの「Advanced > Custom OTA URL」にストアの URL を入力して保存します。

```
http://192.168.1.20:8770?token=<APPSTORE_TOKEN>    LAN ストアの例
https://<project>.pages.dev                          公開ストアの例
```

入力欄を空に戻すと、ビルド時に組み込んだストアに戻ります。ストアの立て方は [ストアを立てる](self-host.ja.md) にあります。

## 純正ファームウェアに戻す

M5Burner で StopWatch の純正ファームウェアを選び、「Erase whole flash before burning」をオンにして書き込みます（M5Stack の [StopWatch の復旧手順](https://docs.m5stack.com/en/guide/restore_factory/stopwatch)）。書き込む前にバックアップを取っていた場合は、`uvx esptool --chip esp32s3 --port <PORT> write-flash 0 backup.bin` で元の状態に戻せます。

## うまくいかないとき

| 表示や症状 | 原因と対処 |
|---|---|
| `Set up Wi-Fi` | Wi-Fi につながっていません。選ぶと設定用のアクセスポイントを開きます（[Wi-Fi につなぐ](#2-wi-fi-につなぐ)） |
| `Turn on Wi-Fi` | Wi-Fi は保存済みですが、オフになっています。選ぶとオンにします |
| `Store not set` | ストアの URL が設定されていません。「Custom OTA URL」を設定します |
| `The store's catalog is not signed` など署名のエラー | インターネット上のストアは、ランチャーに組み込んだ鍵での署名が必要です。[ストアを立てる](self-host.ja.md#公開ストアcloudflare-pages) を確認してください |
| `The store's catalog is signed with a key this watch no longer trusts` | ストアが、この時計で無効と記録した鍵でカタログに署名しています。ストア側で、有効な鍵で署名し直す必要があります |
| `The store sent an older app list than this watch has already seen` | ストアが、時計がすでに読んだものより古い一覧を返しています。ストアの書き出しを確認します |
| インストール後に `its name and version could not be saved` | どれかのアプリが、全アプリ共有の設定用領域（NVS）を使い切っています。入れたアプリは起動できますが、スロットにバージョンと `Update to` が出ません。NVS に空きができたあとで「Reload list」を実行すると表示されます |
| ストアにつながらない | 時計はホスト名（mDNS など）を引けません。ストアの URL は IP アドレスで指定します |
| アプリから戻れない | 電源を入れるときにボタン A を 3 秒押し続けます |

エラーの一覧は [仕様](spec/app-manager.ja.md) の「アプリ一覧の読み込み」と「インストール」にあります。
