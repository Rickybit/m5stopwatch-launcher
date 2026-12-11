# m5stopwatch-launcher

[English](README.md)

M5Stack StopWatch 用の非公式ランチャーとアプリストアです。Wi-Fi 経由でアプリをインストール、更新、削除できます。M5Stack 公式のプロジェクトではありません。

> 開発中のリポジトリです。現在はランチャーメニューとアプリストアのみを含んでおり、音声チャットアバターなどのアプリ本体は今後追加する予定です。

## 仕組み

```
 build machine                         Cloudflare Pages                      StopWatch
+------------------------+  export   +---------------------------+  HTTPS  +-------------------------+
| appstore/publish.py    | --------> | catalog.json + .sig       | <------ | menu (ota_0): Apps      |
|  --store: a git folder |  wrangler | apps/<id>/<version>.bin   |         | slots ota_1, ota_2,     |
|  (one commit/version)  |           | (static, signed catalog)  |         |       ota_3             |
+------------------------+           +---------------------------+         +-------------------------+
```

- ランチャー（`menu/`、`ota_0`）は M5Stack 公式の StopWatch デモランチャーに「Apps」（App Manager）を追加したものです。空きスロットの `ota_1`（4 MiB）、`ota_2`、`ota_3`（各 2 MiB）に最大 3 つのアプリを保存でき、それぞれの起動項目をランチャーに表示します。
- ストア（`appstore/server.py`）は公開した全バージョンを git リポジトリで保持します。LAN 内のサーバーとして動かすことも、静的サイトとして書き出して Cloudflare Pages へ公開することもできます。
- 時計はランチャーに組み込んだ公開鍵（`appstore/store_keys.pem`）でカタログの ECDSA 署名を検証し、各アプリ本体の SHA-256 をカタログの値と照合します。また、署名付きカタログの `serial` を NVS に記録し、以前読み込んだものより古いカタログは拒否します。
- ランチャー自体の更新は USB（M5Burner）だけで行います。カタログで新しいランチャーを告知すると App Manager に表示され、予備の鍵で署名したカタログで漏れた署名鍵を無効にすることもできます（`server.py revoke-key`）。告知も無効化も、USB で書き換えずに時計へ届きます。
- アプリのダウンロード時は画像をいったん PSRAM に読み込んでサイズ、SHA-256、ESP32-S3 イメージヘッダを検証してからフラッシュに書き込みます。通信切断や検証失敗が起きても、スロットにすでに入っているアプリは消えません（PSRAM の空きが足りない場合だけ従来のストリーミング書き込みに切り替わります）。

詳しい仕様は [docs/spec/app-manager.ja.md](docs/spec/app-manager.ja.md) にまとめています。

## 主な機能と安全対策

- NVS（64 KiB）を `ota_3` の後ろ（`0xd20000`）に配置しているため、M5Burner で「Erase whole flash」をオフにしてランチャーを上書き更新しても、Wi-Fi 設定、スロット記録、アプリ設定、`storage`（FAT 2.75 MiB）が残ります。
- 電源投入時またはリセット時に黄色ボタン（ボタン A、`GPIO2`）を 3 秒以上押し続けると、ブートローダーが起動先情報（`otadata`）だけを消去して `ota_0` のランチャーへ戻ります。NVS やインストール済みのアプリは消えません。
- Wi-Fi 設定用とバッジ編集用のアクセスポイントは WPA2 パスワードで保護され、時計の画面に QR コードとパスワードが表示されます。Wi-Fi 接続後でも「Settings > Wi-Fi > Setup AP」から設定用アクセスポイントを再度開けます。
- 時刻は SNTP で UTC 同期され、タイムゾーンは初期値 `JST-9` で「Settings > Time & Date > Timezone」から変更できます。

## 必要な環境

- M5Stack StopWatch
- [PlatformIO](https://platformio.org/)（`pio`。初回ビルド時に pioarduino プラットフォームとメニューのコンポーネントをダウンロードします）
- Python 3.10 以降と git（ストア用）
- Cloudflare アカウントと [wrangler](https://developers.cloudflare.com/workers/wrangler/)（`npx wrangler`。公開ストアを運用する場合）

## ランチャーのビルドと書き込み

```sh
pio run -d menu -t upload --upload-port <PORT>
```

`<PORT>` には時計の USB シリアルポート（例: `/dev/cu.usbmodem1101`）を指定します。このコマンドでブートローダー、パーティションテーブル、ランチャー本体をまとめて書き込みます。

パーティションテーブルは M5Stack 純正ファームウェアと異なるため、初回のみスロット、NVS、`storage` 領域を消去してから書き込んでください。詳しい手順は [既存ウォッチからの移行](docs/spec/app-manager.ja.md#既存ウォッチからの移行) にあります。M5Burner で「Erase whole flash」をオンにして書き込む場合も同じ扱いになります。

### Wi-Fi とストア URL の設定

時計の Wi-Fi 設定ページで接続先 Wi-Fi を設定します。ストア URL は同じページの「Advanced > Custom OTA URL」で指定するか、ビルド前に `.env`（`APPSTORE_URL`）へ記載します。

公開ストア（Cloudflare Pages）と自宅 LAN のセルフホストストアは、時計側だけで切り替えられます。自宅 LAN ストア（`192.168.x.x` などのプライベート IPv4）を使う場合は、「Settings > Wi-Fi > Setup AP」から「Advanced > Custom OTA URL」に `http://192.168.1.20:8770?token=<APPSTORE_TOKEN>` の形式で入力して保存し、時計の「OK」を押してください。プライベート IPv4 の LAN アドレスでは、平文 HTTP と署名なしカタログも利用できます。Custom OTA URL を空に戻すと、ビルド時に埋め込んだストア URL が使われます。

### M5Burner 用の公開ビルド

`.env` の個人設定を含めず、公開ストア URL と公開鍵だけを組み込んだ配布用イメージをビルドするには次を実行します。ビルド後に `.env` の値、ホームディレクトリのパス、秘密鍵やトークンの混入がないかも自動で検査します。

```sh
python3 tools/public_build.py --store-url https://<project>.pages.dev
```

## ストアの運用

公開ストアを新規に構築してデプロイする手順は次のとおりです。

```sh
python3 appstore/server.py keygen ~/.config/m5-appstore/signing.pem > appstore/store_keys.pem   # 初回のみ
python3 appstore/publish.py <app>/.pio/build/<env>/firmware.bin --id hello --name Hello --store ~/m5-appstore/apps
python3 appstore/server.py --store ~/m5-appstore/apps export ~/m5-appstore/site --key ~/.config/m5-appstore/signing.pem
npx wrangler pages deploy ~/m5-appstore/site --project-name <project>
```

自宅サーバーなどで動かす LAN ストア（`server.py serve`）と HTTP API の仕様は [ストアサーバー](docs/spec/app-manager.ja.md#ストアサーバーappstoreserverpy)、公開ストアの詳細は [Cloudflare Pages](docs/spec/app-manager.ja.md#公開ストアcloudflare-pages)、スロット向けアプリの作り方は [アプリの書き方](docs/spec/app-manager.ja.md#スロット向けアプリの書き方) を参照してください。カタログの上限は 256 KB（1 アプリ 10 バージョンとして約 600 バージョン）です。

## クレジットとライセンス

- `menu/` は M5Stack の [M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo)（MIT、`menu/LICENSE`）をベースにしています。変更点の一覧は [menu/README.ja.md](menu/README.ja.md) にあります。
- StopWatch 向け音声チャットアバターの [n-yokomachi/m5-stopwatch-avatar](https://github.com/n-yokomachi/m5-stopwatch-avatar)（MIT）から着想を得ており、`menu/` に一部コードが残っています。
- その他のファイルは MIT License（`LICENSE`）です。ランチャーイメージに含まれるコンポーネントとフォントは [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) に記載しています。
