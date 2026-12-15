# App Manager とアプリストア

[English](app-manager.md)

> この文書は仕組みと仕様のリファレンスです。手順は [導入と使い方](../install.ja.md)、[自作ファームウェアをアプリにする](../make-apps.ja.md)、[ストアを立てる](../self-host.ja.md) の各文書にあります。

時計本体にはランチャーメニューのほかに、個別にビルドしたプログラムを最大 3 つ保持できます。ランチャーの「Apps」（App Manager）から、Wi-Fi 経由でアプリストアのアプリをインストール、更新、再インストール、削除できます。ストアは公開した全バージョンを LAN 上の git リポジトリ（`appstore/server.py`）に保持しており、公開ストアはそのリポジトリから書き出した署名付きの静的コピーを Cloudflare Pages で配信する構成です（[公開ストア](#公開ストアcloudflare-pages)）。

```
 build machine (Mac)                    store (Ubuntu, LAN)                    StopWatch
+---------------------+   HTTP PUT    +------------------------+   HTTP GET   +-----------------------+
| pio run             | ------------> | appstore/server.py     | <----------- | menu (ota_0): Apps    |
| appstore/publish.py |  admin token  | git repo: one commit   |  read token  | ota_1 4 MiB           |
+---------------------+               | and tag per version    |              | ota_2 2 MiB           |
                                      +------------------------+              | ota_3 2 MiB           |
                                                                              +-----------------------+
```

## スロット

| スロット | パーティション | オフセット | サイズ | 用途 |
|---|---|---|---|---|
| (メニュー) | `ota_0` | `0x20000` | 5 MiB | ランチャーメニュー |
| 1 | `ota_1` | `0x520000` | 4 MiB | 4 MiB までのアプリ |
| 2 | `ota_2` | `0x920000` | 2 MiB | 2 MiB までのアプリ |
| 3 | `ota_3` | `0xb20000` | 2 MiB | 2 MiB までのアプリ |

全体のパーティション表は [`menu/partitions.csv`](../../menu/partitions.csv) にあります。`0xd000` に `otadata`、`0xf000` に `phy_init`、続いて上記の 4 つのアプリパーティション、`0xd20000` に `nvs`（64 KiB）、`0xd30000` に `storage`（FAT、2.75 MiB）、`0xff0000` に `coredump` を配置しています。ESP32 のアプリイメージはどの OTA パーティションからでも起動できるため、スロットはビルド時ではなくインストール時に決まります。

`nvs` はメニューとすべてのアプリで共有し、メニューの Wi-Fi 設定やスロット記録と各アプリが保存するデータを置きます。M5Burner でメニューを更新すると `0x0` からメニュー末尾までが上書きされるため、`nvs` をスロットの後ろに配置して消えないようにしています（M5Stack の純正テーブルでは `0x9000`、16 KiB です）。64 KiB は 32 バイトのエントリ約 1,900 件分に相当し、初期状態の時計では約 180 件を使います。

スロットを指定しない場合、App Manager は次の順でインストール先を決めます。

1. 同じアプリがすでに入っているスロット（更新時は上書き）
2. イメージが収まる最も小さい空きスロット
3. 収まるスロットの中から利用者が選んだスロット（確認後に既存アプリを上書き）

各スロットの中身の記録は NVS の名前空間 `appslots` にパーティションラベル（`ota_1` など）をキーとした JSON で保存します。項目は `id`、`name`、`version`、`icon`、`url`、`sha256`、`size`、`entries` です。USB 経由で直接書き込んだスロットには記録がないため、`App N` として表示するか、イメージのプロジェクト名が Arduino コアの `arduino-lib-builder` 以外であればそのプロジェクト名で表示します。アプリ一覧を読み込んだとき、記録のないスロットのイメージ（末尾に付加された SHA-256）がストア上のバージョンと一致すれば、ストアの情報から記録を補います。

## ランチャー

| 項目 | 動作 |
|---|---|
| インストール済みアプリの各起動項目 | 開くと NVS（名前空間 `launch`、キー `mode`、u8）にモードを書き込み、イメージを検証してからスロットを起動パーティションに設定して再起動します。 |
| `Apps` | App Manager を開きます。 |

`--entry` を付けずに公開したアプリはアプリ名・mode 0 の起動項目を 1 つ持ち、最大 4 つの起動項目を定義できます。たとえば `--entry Avatar=0:avatar --entry "Mac Pad=1:mac_pad"` で公開すると、`Avatar`（mode 0）と `Mac Pad`（mode 1）の 2 項目が並びます。メニューは起動時にスロットごとに 4 枠の起動項目を生成し、未使用の枠と空きスロットの枠を非表示にします。

起動項目のアイコンは `avatar`（目）、`mac_pad`、その他のアイコン（下向き矢印のタイル）の 3 種を内蔵しています。

### アイコンの変更

「Settings > Launcher > Icons」は、バッジ編集と同じアクセスポイント（WPA2、QR コードで接続）で設定ページを開きます。画像の切り抜きと変換はスマートフォンのブラウザが行い、時計は受け取ったデータを `storage` に保存します。ランチャーは、保存したアイコンがあれば元のアイコンの代わりに表示します。

| 項目 | 内容 |
|---|---|
| ファイル | `/spiflash/icons/<キー>.565`。200 x 200 ピクセルの RGB565（上位バイトが先）だけを並べた 80,000 バイト |
| ストアから入れたアプリのキー | `app-<id>-<mode>`。スロット番号を含まないため、更新しても、別のスロットに入れ直しても同じアイコンを使う |
| 記録のないスロットのキー | `usb-<表示名>`。アプリ一覧を読み込んで記録が補われると `app-…` に変わり、元のアイコンに戻る |
| メニュー内蔵アプリのキー | `sys-<名前>` |

- ファイルがないときと、大きさが 80,000 バイトでないときは、元のアイコンを表示します。`storage` は全アプリで共有するため、他のアプリがファイルを消してもメニューは動きます。
- App Manager でアプリを削除したときと、インストールが終わったときに、どのスロットにもないアプリのアイコンを消します。
- 表示中のアイコンは PSRAM に 1 枚 80 KB を使います。App Manager を開くと解放し、ランチャーに戻ると読み直します。

## App Manager の画面

| 画面 | 内容 |
|---|---|
| Home | `Menu` に `Update to <version>`（アプリ一覧が新しいメニューを告知している場合のみ。[メニューの更新告知](#メニューの更新告知)参照）。`App slots` に各スロットの 1 行表示（`1. Avatar 0.3.0`、`2. Empty (2.0 MB)`）。`Store` に `Browse apps`、`Reload list` |
| Menu update | `Menu <latest> is out. This watch has <running>.` と、M5Burner で Erase をオフにして書き込む手順。タップで戻る |
| Slot | 各起動項目の `Open <entry>`、`Update to <latest>`（ストアに新しいバージョンがある場合）、`Reinstall <version>`、`Other versions`、`Delete`。空きスロットでは `Install an app` |
| Store | アプリごとの 1 行表示と最新バージョン |
| App | バージョン一覧（新しい順、最大 10 件）とサイズ。スロット N に入っているバージョンには `(in N)` を表示 |
| Installing | `Connecting` のあと、`Downloading` と `Writing ota_1` を順にプログレスバーと `<done> / <total> KB` 付きで表示（ストリーミング時は `Writing ota_1` のみ）。終了するまで戻る操作は無効 |

ほかのメニューアプリと同様に、両ボタン（黄色と青）を長押しすると 1 画面前に戻り、Home からは App Manager を終了します。アプリ一覧の読み込み中に戻ると読み込みはバックグラウンドで継続し、再度ストア画面を開くと完了を待ちます。アプリ一覧は起動ごとに 1 回（および `Reload list` 実行時）だけ読み込むため、`Update to`（スロットのものもメニューのものも）はストア画面を開くか `Reload list` を実行したあとに表示されます。ストアや Wi-Fi のエラーは画面に表示され、タップで戻ります。

App Manager には Wi-Fi が必要です。接続していないときは `Set up Wi-Fi` を表示します。選ぶと設定用のアクセスポイントを開き、Settings > Device > Setup AP と同じ画面に QR コードとパスワードを表示します。Wi-Fi が保存済みなら `Try again` も表示し、オフになっていれば `Turn on Wi-Fi`（Settings > Wi-Fi と同じ設定）も表示します。新しい時計の Wi-Fi は、これらの操作でオンにするまでオフです。

### 接続先ストアの選択

時計側で設定したストア URL が優先されます。「Settings > Device > Setup AP」から開く Wi-Fi 設定ページ（Wi-Fi が未保存のまま Wi-Fi をオンにしたときも開きます）の「Advanced > Custom OTA URL」で指定でき、NVS の `wifi` / `ota_url` に保存されます。Setup AP 画面で「OK」をタップすると AP を閉じて保存済みの Wi-Fi に再接続します。読み取りトークン付きの LAN ストアでは `http://192.168.1.20:8770?token=<APPSTORE_TOKEN>` のように末尾へトークンを付けます。時計側に URL が設定されていない場合はビルド時に `.env`（`APPSTORE_URL`、`APPSTORE_TOKEN`）から組み込んだストアを使い、スキームを省略した URL には `https://` を補います。

| 項目 | インターネットストア | LAN ストア（`10/8`、`172.16/12`、`192.168/16`、`127/8`、`169.254/16` の IPv4） |
|---|---|---|
| 通信方式 | HTTPS のみ（フル証明書バンドルを使用） | HTTP または HTTPS |
| `catalog.json` | `appstore/store_keys.pem` の鍵による署名（`catalog.sig`）が必須 | `catalog.sig` があれば検証。署名なしも許可 |
| `/catalog.json` 非対応の古い `server.py` | 非対応 | `/api/apps?limit=10` を使用 |
| `X-Token` | ストア自身のホストにのみ送信し、リダイレクト先ホストには送らない | 同左 |

リダイレクト（301、302、303、307、308）は最大 5 回までたどります。HTTPS の URL から平文 HTTP へのリダイレクトは許可しません。

### アプリ一覧の読み込み

1. `GET <store>/catalog.json`（最大 256 KB）を取得します。`format` が 1 より大きい場合は拒否します（`The store's catalog is newer than this menu`）。M5Burner で配布したランチャーは Wi-Fi で自己更新できないため、公開ストアは `format: 1` との互換性を保つ必要があります。
2. `GET <store>/catalog.sig` を取得します。`catalog.json` の生バイト列に対する ECDSA P-256 / SHA-256 署名（DER 形式）であり、メニューに組み込んだ公開鍵のいずれかで検証に通る必要があります。失敗時は `The store's catalog is not signed`、`The catalog's signature does not match this menu's store key`、`This menu was built without the store's key` のいずれかを返します。
3. 検証を通過したカタログ内の SHA-256 が各アプリイメージの正当性を裏づけます。これにより、配信ホストや通信経路上の第三者がイメージを差し替えても検知できます。
4. 署名自体には有効期限がないため、削除済みのバージョンを再出現させる目的で古い署名付きカタログが再送される恐れがあります。これを防ぐため、時計はカタログの `serial`（ストア最終更新時刻の秒数）をストアごとに NVS（`appslots` / `cat<ストア URL の SHA-256 先頭 8 桁>`）へ保存し、保存値より小さい `serial` の署名付きカタログを拒否します（`The store sent an older app list than this watch has already seen`）。あわせて、そのカタログに署名した鍵（`cak<同じ 8 桁>`、鍵の[短縮 ID](#署名鍵と無効化)）も保存します。`serial` のないカタログは 0 とみなすため、`serial` 付きカタログを一度読み込むまでは受理されます。署名なしの LAN カタログでは確認しません。なお、時計がすでに見た最新カタログを返し続けて以後の更新を隠す挙動までは防げず、それを防ぐには定期的な再署名を伴う有効期限が必要になります。
5. 署名付きカタログは署名鍵を無効にできます（`revoked_keys`）。時計は、無効と記録した鍵で署名されたカタログを拒否します（`The store's catalog is signed with a key this watch no longer trusts`）。[署名鍵と無効化](#署名鍵と無効化)参照。
6. カタログは署名の有無にかかわらず最新のメニューを告知できます（`menu`）。[メニューの更新告知](#メニューの更新告知)参照。

メニューは `catalog.json` の知らない項目を無視します。そのため `menu` と `revoked_keys` は `format` を変えずに追加しており、古いメニューも同じカタログを読めます。

### メニューの更新告知

メニュー自体は Wi-Fi では更新しません。メニューの更新は M5Burner（または esptool）で USB から書き込みます。これにより、アプリが何をしても復帰手段（起動時にボタン A で `ota_0` を起動）が保たれます。App Manager は更新があることを知らせるだけです。

メニューのビルドごとに、`menu/scripts/env_config.py` がバージョンとビルド番号を組み込みます。`MENU_VERSION` はリポジトリの `git describe --tags --always --dirty`、`MENU_BUILD` はソースのコミット時刻（秒。git のチェックアウト外では `0`）です。ストアは公開中の最新メニューを同じ 2 つの値で告知します。

```json
"menu": {"version": "v0.3.0", "build": 1800000000}
```

`menu.build` が実行中のメニューの `MENU_BUILD` より大きいと、Home に `Menu` > `Update to <version>` を表示します。`MENU_BUILD` が 0（git なしでビルド）のメニューでは表示しません。`version` が 1〜40 文字の印字可能な ASCII でない場合や `build` が 0 の場合は無視します。告知は時計の状態を何も変えないため、署名なしの LAN カタログからも読みます。

### 署名鍵と無効化

`appstore/store_keys.pem` の各公開鍵には ID があります。DER 形式の `SubjectPublicKeyInfo`（PEM の base64 部分）の SHA-256 で、16 進 64 桁です。先頭 12 桁が短縮 ID で、ツールの表示と NVS のキーに使います。`env_config.py` は鍵とその ID をファイルの順にメニューへ組み込みます（ID の計算は `appstore/store_keys.py`）。

署名付きカタログには、時計に信頼をやめさせる鍵の ID を書けます。

```json
"revoked_keys": ["<16 進 64 桁>", ...]
```

時計は適用した ID を NVS（`appslots` / `rk<短縮 ID>`、`u8` の 1）に記録します。これは永続的で、全ストア共通です。どのカタログも無効化を取り消せず、メニューを更新しても残ります（NVS は消えないため）。規則は次のとおりです。

- 無効化が効くのは、時計がまだ信頼している鍵で署名検証に通ったカタログだけです。署名なしカタログでは無効化できません。
- **鍵が無効にできるのは、`store_keys.pem` でその鍵より前にある鍵だけです。** 2 番目の鍵で署名したカタログは 1 番目を無効にでき、1 番目の鍵で署名したカタログは何も無効にできません。自分自身、後ろの鍵、メニューに組み込まれていない ID の無効化は無視します（ログには残します）。そのため、漏れた鍵を持つ者が差し替え先の鍵を無効にすることはできず、ファイルの最後の鍵は決して無効になりません。
- 無効な鍵で署名されたカタログは拒否します。
- 保存済みの最大 `serial` は、それを読んだカタログの署名鍵（`cak`）がその後無効になった場合、または鍵を記録していない古いメニューが保存したもので、いずれかの鍵が無効になっている場合に数えなくなります。漏れた鍵を持つ者が遠い未来の `serial` を送り、正規ストアのカタログを締め出すのを防ぐためです。

このため `store_keys.pem` は末尾に追記するだけで、並べ替えてはいけません。1 番目の鍵で署名し、2 番目はオフラインで保管する予備です。1 番目が漏れたら予備で署名して 1 番目を無効にします（[漏れた鍵の差し替え](#漏れた鍵の差し替え)）。そのあと新しい予備をファイル末尾に追加してメニューを配布し、いま署名している鍵を無効にできる鍵を再び用意します。

### インストール

イメージはまず PSRAM へダウンロードして検証してからスロットへ書き込むため、ダウンロードに失敗してもスロット内の既存アプリは残ります。PSRAM に収まらない場合だけ、従来のメニューと同様にダウンロードしながらスロットへ直接書き込みます（ストリーミング）。

1. `GET <store><url>` を送信します（ストア自身のホストにのみ `X-Token` を付与）。応答は HTTP 200 である必要があり、`Content-Length` がある場合はカタログのサイズと一致する必要があります（チャンク転送など `Content-Length` がない応答は受理し、後続のバイト数と SHA-256 で判定します）。この時点ではスロットを変更しません。
2. ステージングでは PSRAM に少なくとも 512 KB の空きが残る場合に限り、64 KB 単位でイメージ全体の領域を確保します（数 MB の連続空きブロックは不要です）。確保した領域へ `Downloading` 表示でダウンロードしながら SHA-256 を計算し、完了後に次の 3 点を確認します。
   - 受信バイト数がカタログのサイズと一致すること（超過も拒否）
   - SHA-256 がカタログの値と一致すること
   - イメージ先頭が本チップ（ESP32-S3）向けの ESP-IDF アプリヘッダ（`0xE9`）であること

   手順 1 の失敗、ダウンロード中断、検証失敗のいずれかが起きた場合は PSRAM を解放してエラーを表示し、スロットと記録は一切変更しません。スロットに既存アプリが入っている場合、エラー末尾に `The app already in the slot (<name>) was kept.` が付きます（ストリーミング対象だったイメージが手順 1 で失敗した場合も同じです）。
3. 書き込みでは `esp_ota_begin(OTA_WITH_SEQUENTIAL_WRITES)` でスロットを開いてから記録を消し、`Writing ota_N` 表示で PSRAM から 4 KB ずつ内部 RAM のバッファ経由で `esp_ota_write` へ渡します。フラッシュ書き込み中は PSRAM キャッシュが停止するため、フラッシュへ PSRAM から直接読み出さない構成です。書き込んだバイト列の SHA-256 を再度計算して PSRAM 上のデータ化けがないことも確認し、PSRAM を解放します。
4. フラッシュ書き込み失敗、2 回目の SHA-256 不一致、`esp_ota_end` のイメージ検証失敗が起きた場合は、スロット先頭 4 KB を消去して空きスロットとし、`The slot is now empty.` で終わるエラーを表示します。
5. 問題なければスロット記録を保存します。起動パーティションは変更しないため、次回起動時もメニューが起動します。アプリが NVS を使い切っていて記録を保存できないときも、インストールは完了として扱い、保存できなかったことを画面に表示します。アプリは起動できますが、あとでアプリ一覧を読み込んで記録が補われるまで、USB で書き込んだスロットと同じく記録なしで表示します。

PSRAM が足りない場合のストリーミング書き込みでは、空き PSRAM と最大連続ブロックを警告ログに出力したうえ、スロットを開いて記録を消し、ダウンロードしながら 4 KB ずつ `esp_ota_write` で書き込みつつ SHA-256 を計算します（画面表示は `Writing ota_N`）。ダウンロード中断、SHA-256 不一致、`esp_ota_end` 失敗時はスロット先頭 4 KB を消去し、`The slot is now empty.` で終わるエラーを表示します（既存アプリはこの時点で上書きされています）。

シリアルログには `downloading <id> <version> (<KB> KB) into ota_N`（PSRAM ステージング時は `(staged in PSRAM)` 付き）、256 KB 地点と以後 1 MB ごとの進捗速度、完了時の `installed … (<ms> ms, <KB/s> KB/s)` を出力します。失敗時は `install failed: …` または `app list failed: …` を出力します。

`Delete` はスロット先頭 4 KB（イメージヘッダ）と記録を消去します。ストア側は変更しません。

## ストアサーバー（`appstore/server.py`）

Python 3.10 以降と git のみで動作し、外部パッケージは不要です。時計と同じ LAN 上の任意のマシンで動かせますが、以下の手順は Ubuntu サーバー向けに書いています。

### 設定項目

環境変数、または `--env-file` で指定した `KEY=VALUE` ファイル（既定はリポジトリ直下の `.env`）から読み込みます。

| 設定名 | 既定値 | 意味 |
|---|---|---|
| `APPSTORE_DIR` | `~/m5-apps` | ストア用 git リポジトリ（初回起動時に作成）。下の Ubuntu 手順では `~/m5-appstore/apps` に設定します。 |
| `APPSTORE_HOST` | `0.0.0.0` | 待ち受けアドレス |
| `APPSTORE_PORT` | `8770` | ポート番号 |
| `APPSTORE_TOKEN` | | 読み取りリクエスト（`X-Token`）に必要なトークン。未設定だと同一ネットワーク内の誰でもイメージを取得できます。`.env` からビルドしたイメージには Wi-Fi パスワードやトークンが埋め込まれます（公開ビルドには含まれません）。 |
| `APPSTORE_ADMIN_TOKEN` | | HTTP 経由の publish、delete、restore に必要なトークン。未設定だとこれらの操作は拒否されます。読み取りにも使えます。 |
| `APPSTORE_SIGNING_KEY` | | ECDSA P-256 秘密鍵（`server.py keygen` で作成）のパス。設定すると `/catalog.sig` を返し、`export` 時にも `catalog.sig` を出力します。 |

### Ubuntu での起動手順

コード、設定、ストア本体、systemd ユニットのすべてを `~/m5-appstore` フォルダ 1 か所にまとめます。ホームディレクトリのほかの場所には何も書かないため、`systemctl --user disable --now m5-appstore` のあとにフォルダを消せば削除できます。

```
~/m5-appstore/
  appstore/            このリポジトリの appstore/ のコピー（server.py、esp_image.py、publish.py）
  apps/                ストア本体（APPSTORE_DIR、git リポジトリ）
  .env                 APPSTORE_TOKEN、APPSTORE_ADMIN_TOKEN、APPSTORE_DIR（パーミッション 600）
  m5-appstore.service  systemd ユーザーユニット
```

ビルドマシン側で次のコマンドを実行します。

```sh
ssh <server> mkdir -p m5-appstore
tar --exclude=__pycache__ -cf - appstore | ssh <server> tar -xf - -C m5-appstore
```

サーバー側で次のコマンドを実行します。

```sh
cd ~/m5-appstore
umask 077
cat > .env <<EOF
APPSTORE_TOKEN=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
APPSTORE_ADMIN_TOKEN=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
APPSTORE_DIR=$HOME/m5-appstore/apps
EOF
python3 appstore/server.py serve      # appstore/ の隣にある ../.env（~/m5-appstore/.env）を読み込む
```

systemd のユーザーサービスとして常駐させる場合は、`~/m5-appstore/m5-appstore.service` を作成します。

```ini
[Unit]
Description=StopWatch app store

[Service]
ExecStart=/usr/bin/python3 %h/m5-appstore/appstore/server.py --env-file %h/m5-appstore/.env serve
WorkingDirectory=%h/m5-appstore
Restart=on-failure

[Install]
WantedBy=default.target
```

```sh
systemctl --user enable --now ~/m5-appstore/m5-appstore.service   # ~/.config/systemd/user にリンクを作成
loginctl enable-linger "$USER"   # ログインセッションなしでも起動を維持
```

`APPSTORE_TOKEN` と `APPSTORE_ADMIN_TOKEN` を、`APPSTORE_URL=http://<サーバーの LAN アドレス>:8770` と合わせてビルドマシンの `.env` にコピーします。時計には mDNS や tailnet の名前解決がないため、ホスト名ではなく IP アドレスを指定してください。あとからコードを更新するときは、`appstore/` をコピーし直して `systemctl --user restart m5-appstore` を実行します。

ファイアウォールが有効な場合は `sudo ufw allow from 192.168.0.0/16 to any port 8770 proto tcp` のように LAN に合わせて許可してください。

### ストアのディレクトリ構成と履歴

```
~/m5-appstore/apps/        (APPSTORE_DIR)
  README.md
  <id>/app.json             {"name": "Avatar", "icon": "avatar", "entries": [{"name", "mode", "icon"}]}
  <id>/<version>.bin
  <id>/<version>.json       {"version", "seq", "size", "sha256", "digest", "project", "built", "idf", "source", "notes", "published"}
  menu.json                 {"version", "build"}: カタログが告知するメニュー（server.py menu）
  revoked_keys.json         {"revoked": [<鍵 ID>, ...]}: カタログで無効にする鍵（server.py revoke-key）
```

| 操作 | git 上の記録 |
|---|---|
| publish | コミット `Publish <id> <version>`（notes があれば本文に記載）とタグ `<id>/<version>` |
| delete | コミット `Delete <id> <version>`。タグは残る |
| restore | コミット `Restore <id> <version>`（タグからファイルを復元） |
| `menu` | コミット `Announce menu <version>`（`menu.json` を書く） |
| `revoke-key` | コミット `Revoke store key <短縮 ID>`（`revoked_keys.json` に追加） |

同じバージョン文字列は削除後であっても 1 度しか公開できません。削除したバージョンを戻すには `restore` を使います。`seq` はアプリ内のバージョン順を表し、最も新しい公開が最大値となり、ストアに残っている中で最大の `seq` がカタログの `latest` になります。

`sha256` はファイル全体のハッシュで、時計がダウンロード時に検証します。`digest` は ESP-IDF がイメージ末尾に付加する SHA-256 で、インストール済みアプリに対して `esp_partition_get_sha256()` が返す値です。`source` はビルド元の git コミット（未コミット変更があれば `-dirty` 付き）です。

### コマンド一覧

```sh
python3 server.py serve
python3 server.py list            # アプリとバージョン一覧
python3 server.py list --all      # 削除済みバージョンも含めて表示
python3 server.py log             # ストアの git ログ
python3 server.py delete <id> <version>
python3 server.py restore <id> <version>
python3 server.py export <dir>     # Cloudflare Pages 向けの静的ストアを出力
python3 server.py keygen <key.pem> # 署名鍵を作成し、公開鍵を標準出力に表示
python3 server.py keys             # store_keys.pem の鍵、短縮 ID、無効にしたものを表示
python3 server.py revoke-key <key> # PEM ファイル（公開鍵または秘密鍵）か ID（12 桁以上の 16 進）
python3 server.py menu <release.json>  # メニューのリリースを告知（tools/public_build.py が書き出す）
```

`keys` と `revoke-key` は `appstore/store_keys.pem` を読みます（別のファイルは `--keys FILE`）。`revoke-key` は、鍵がそのファイルにない場合と、最後の鍵（どのカタログも無効にできない）の場合に警告します。`menu` は告知済みより小さいビルド番号のリリースを拒否し、同じリリースの再告知では何も変えません。どちらも次の `export` から（`serve` ならすぐに）時計に届きます。

`--store DIR` と `--env-file FILE` はサブコマンドより前に指定します。ストアは通常の git リポジトリなので、`git -C ~/m5-appstore/apps log` や `git show <id>/<version>:<id>/<version>.bin > old.bin` なども使えます。イメージは 1 つあたり数 MB なので、数百バージョンのストアでは約 1 GB 程度です。

### HTTP API

| メソッド | パス | トークン | 応答 |
|---|---|---|---|
| `GET` | `/` | 不要 | `m5 appstore ok` |
| `GET` | `/catalog.json` | read | `{"format": 1, "generated", "serial", "menu", "revoked_keys", "apps": [...]}`。時計が読むカタログ（1 アプリ 10 バージョン）。ストアが変わらない限り同一バイト列を返す。`generated` と `serial` は最新コミット時刻（ISO 8601 と秒数）。`menu` と `revoked_keys` はストアにある場合だけ含む |
| `GET` | `/catalog.sig` | read | カタログの署名（`APPSTORE_SIGNING_KEY` 未設定時は `404`、ストアがその鍵を無効にしていれば `409`） |
| `GET` | `/api/apps?limit=N` | read | `{"apps": [{"id", "name", "icon", "entries", "latest", "versions": [{..., "url"}]}]}`。新しい順で最大 `N` 件（`limit` 省略時は全件）。時計は 10 件を要求する |
| `GET` | `/apps/<id>/<version>.bin` | read | アプリイメージ本体 |
| `PUT` | `/api/apps/<id>/<version>?name=&icon=&entries=&notes=&source=` | admin | ボディにイメージ本体。`201` でバージョンの記録 JSON を返す |
| `DELETE` | `/api/apps/<id>/<version>` | admin | `{"ok": true}` |
| `POST` | `/api/apps/<id>/<version>/restore` | admin | バージョンの記録 JSON |

エラー応答は `{"error": "..."}` 形式で、ステータスコードは `400`（不正な id、version、name、イメージ）、`401`（トークン不一致）、`403`（admin トークン未設定）、`404`、`409`（公開済みまたは存在済みのバージョン）、`413`（4 MiB 超過）です。

| 項目 | ルール |
|---|---|
| `id` | 英数字で始まる 1〜32 文字（`a-z 0-9 _ -`） |
| `version` | 1〜40 文字（`A-Z a-z 0-9 . _ + -`） |
| `name` | 1〜32 文字の表示可能な ASCII 文字（ランチャーのフォントが ASCII のみ対応）。省略時は id |
| `icon` | 16 文字までの `a-z 0-9 _ -`。`avatar` と `mac_pad` は内蔵アイコン、その他は汎用アイコン |
| `entries` | 最大 4 件の JSON 配列 `{"name", "mode" (0-255), "icon"}`。指定すると保存済みの配列を置き換える |
| image | ESP32-S3 アプリイメージ（マジック `0xE9`、chip id 9）、末尾 SHA-256 が有効、最大 4 MiB |

## アプリの公開（`appstore/publish.py`）

```sh
pio run -d <app>
python3 appstore/publish.py <app>/.pio/build/<env>/firmware.bin --id hello --name Hello
python3 appstore/publish.py <image> --id hello --store ~/m5-appstore/apps   # サーバー不要でストアフォルダへ直接登録
```

| オプション | 既定値 | 意味 |
|---|---|---|
| `--id` | （必須） | ストア上のアプリ ID |
| `--name` | 保存済みの名前、新規アプリは id | ランチャー上の表示名 |
| `--icon` | 保存済みのアイコン | `avatar`、`mac_pad`、または空 |
| `--entry NAME=MODE[:ICON]` | 保存済みの項目、新規アプリは mode 0 の 1 項目 | 起動項目（複数指定可）。保存済みの一覧を置き換える |
| `--version` | イメージ側リポジトリの `git describe --tags --always --dirty` | 未コミット変更があるビルドには重複回避のため `.<YYYYMMDDHHMMSS>` を付与する。読みやすいバージョンにするには元リポジトリにタグ（`git tag v1.0.0` など）を付ける |
| `--notes` | | バージョン記録と git コミット本文に保存するメモ |
| `--store DIR` | | サーバーへ送信せず、指定したストアフォルダへ直接コミットする |
| `--server`、`--token` | `.env` の `APPSTORE_URL`、`APPSTORE_ADMIN_TOKEN` | 起動中の `server.py` へアップロードするときに使う |
| `--dry-run` | | イメージの検証だけ行い、送信予定の内容を表示する |

ESP32-S3 アプリイメージでないファイル、SHA-256 が壊れたファイル、4 MiB を超えるファイルは拒否し、全スロットに入るか `ota_1` のみかも表示します。

## 公開ストア（Cloudflare Pages）

公開ストアは Cloudflare Pages（`<project>.pages.dev`）上の静的フォルダです。無料で独自ドメイン不要、HTTPS 対応、リダイレクトなし、Free プランでも静的リクエスト数と帯域に制限がなく、1 ファイル最大 25 MiB まで配置できます。公開・削除・復元の管理は引き続き上記の git ストアフォルダで行い、ビルドマシン上（`publish.py --store`）でも LAN の `server.py` の裏でも同じように運用できます。

```
<dir>/
  catalog.json             GET /catalog.json と同一の内容
  catalog.sig              カタログの署名（署名鍵を指定した場合）
  apps/<id>/<version>.bin  カタログ掲載分のイメージ（1 アプリ最新 10 件）
  _headers                 catalog は no-cache、イメージは immutable
  index.html               ブラウザ閲覧用のアプリ一覧ページ
```

### 署名鍵の作成（初回のみ）

```sh
python3 appstore/server.py keygen ~/.config/m5-appstore/signing.pem > appstore/store_keys.pem
```

秘密鍵はリポジトリに含めず、`export` を実行する環境で `APPSTORE_SIGNING_KEY` にパスを指定します。公開鍵の `appstore/store_keys.pem` はコミットしてメニューに組み込みます。同じ手順で 2 本目の鍵を作り、その公開鍵を `store_keys.pem` の末尾に追記（`>>`）して、秘密鍵はオフラインで保管します。これが 1 本目を[無効にできる](#署名鍵と無効化)予備になります。ファイルの順序は変えないでください。あとから鍵を足すときは、末尾に追記したメニューを先に配布してから、その鍵で署名します。メニューは Wi-Fi で自己更新できないためです。

### 漏れた鍵の差し替え

署名鍵（`store_keys.pem` の 1 番目）が漏れた場合:

```sh
python3 appstore/server.py --store ~/m5-appstore/apps revoke-key <漏れた鍵またはその ID>
APPSTORE_SIGNING_KEY=<予備の鍵> python3 appstore/server.py --store ~/m5-appstore/apps export ~/m5-appstore/site
npx wrangler pages deploy ~/m5-appstore/site --project-name <project>
```

各時計は、このカタログを読んだ時点で漏れた鍵を信頼しなくなります。`export` はストアが無効にした鍵での署名を拒否し、`store_keys.pem` から作ったメニューが無効化を無視する場合（無効にした鍵が署名鍵より後ろにある、またはファイルにない）や、カタログ全体を拒否する場合（署名鍵がファイルにない）に警告します。そのあと新しい予備を作って `store_keys.pem` に追記し、それを含むメニューを公開してください。なお、漏れた鍵が悪用されるまでに一度もストアを読まなかった時計は、その鍵を信頼したままです。無効化はカタログを読んだ時計にしか届きません。

### 公開手順

```sh
python3 appstore/publish.py <image> --id hello --store ~/m5-appstore/apps
python3 appstore/server.py --store ~/m5-appstore/apps export ~/m5-appstore/site   # 署名鍵が必要
npx wrangler pages deploy ~/m5-appstore/site --project-name <project>
```

`export` は自身が書き出していないフォルダ、ストアが無効にした署名鍵、フォルダ内の既存カタログより古い（`serial` が小さい）ストア、`leak_check.scan_bytes` に通らないイメージ（LAN 向けに `--allow-leaks` で入れたイメージの流出防止）を拒否します。公開ストアの書き出しは必ず同じストアフォルダから行ってください。Wrangler には Cloudflare アカウント（`npx wrangler login` または Pages Edit 権限の `CLOUDFLARE_API_TOKEN`）が必要です。デプロイ時はサイト全体が更新され、変更のあったファイルだけがアップロードされます。

### 公開ビルドと M5Burner

```sh
python3 tools/public_build.py --store-url https://<project>.pages.dev
```

空の設定ファイルを使ってメニューをビルドし（ストアトークンや LAN アドレスを含めず、公開ストア URL と `appstore/store_keys.pem` を組み込み）、`.env` の値、ホームディレクトリのパス、秘密鍵やトークンが混入していないかを `appstore/leak_check.py`（`appstore/publish.py` でも実行）で検査したうえで `dist/` に書き出します。`APPSTORE_PUBLIC_KEYS`、`0.0.0.0`・`127.0.0.1`・`localhost` の各アドレス、公開ストアの URL と同じ `APPSTORE_URL` は、混入とみなしません。

| ファイル | 提出先 |
|---|---|
| `stopwatch-menu-<version>.bin` | M5Burner（Web: https://burner.m5stack.com、デバイス: StopWatch）。`0x0` から書き込む単一ファイルで、ブートローダー、パーティションテーブル、メニュー（`firmware.factory.bin`）を含み、`ota_1` より手前で終わります。 |
| `stopwatch-menu-<version>.json` | `{"version", "build", "file", "size", "sha256"}`。M5Burner で公開されたら `python3 appstore/server.py menu dist/stopwatch-menu-<version>.json` を実行して書き出し・デプロイすると、古いメニューの時計に[更新告知](#メニューの更新告知)が出ます。 |

`<version>` は `git describe`、ビルド番号はソースのコミット時刻なので、公開ビルドには git のチェックアウトが必要です（`MENU_BUILD` が 0 だと失敗します）。バージョンが読みやすいよう、リリース前にコミットへタグを付けてください（`git tag v0.3.0`）。

M5Burner のブラウザ書き込み（Chrome または Edge）では `0x0` から書き込み、「Erase whole flash before burning」のチェックがあります。初回導入時はオンにしてください。2 回目以降のメニュー更新ではオフにすると、ファイルが `ota_1` より手前で終わるため、スロットのアプリ、NVS（Wi-Fi 設定、スロット記録、アプリが保存した設定）、`storage` が残ります。M5Burner にアップロードしたバージョンは公開前に M5Stack の審査を受けます。

新しい利用者は M5Burner でメニューを書き込み、ランチャーの Wi-Fi 設定ページで Wi-Fi を設定してから「Apps」でアプリをインストールします。

## スロット向けアプリの書き方

StopWatch 向けの ESP-IDF または Arduino-ESP32 プログラムであればスロットに入れられます。次の点に注意してください。

- メニューへ戻る処理を用意する: アプリから戻る手段がないと、復旧するまで時計はそのアプリを起動し続けます。ブートローダーの安全策（ボタン A / `GPIO2` の `CONFIG_BOOTLOADER_FACTORY_RESET`）として、電源投入時またはリセット時に黄色ボタン（ボタン A）を 3 秒長押しすれば、`otadata` だけを消去して NVS やアプリを残したまま `ota_0`（メニュー）へ戻れます。M5Burner で消去なしに再書き込みしても `otadata` は初期化されます。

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

  USB 書き込みの中断などでメニューイメージが壊れている場合、`esp_ota_set_boot_partition` は切り替えを拒否します。起動パーティションはアプリ自身のスロットのまま残るため、そのまま再起動するとアプリが再び立ち上がります。理由を画面に表示してアプリ内にとどまってください。
- モード切り替え（任意）: 複数の起動項目を持つアプリは起動時に NVS の名前空間 `launch`、キー `mode`（u8）を読み取ります。キーがなければ mode 0 です。
- `pio run -t upload` で書き込まない: このコマンドはブートローダー、パーティションテーブル、アプリを先頭アプリパーティションの `ota_0` に書き込むため、メニューを上書きしてしまいます。ストアへ公開して時計からインストールするか、`esptool` でスロットのオフセットへ直接書き込んでください。
- Arduino の `Update` / `ArduinoOTA` や `esp_ota_get_next_update_partition(NULL)` を使わない: これらは「次の」OTA パーティションに書き込みます。`ota_3` から実行すると次のパーティションは `ota_0` になるため、ランチャーメニューが上書きされます。アプリの更新はメニューの App Manager に任せてください。
- 同じパーティション表を使う: `board_build.partitions` に `menu/partitions.csv` のコピーを指定します。プログラムは実行時にフラッシュからパーティション表を読むため、ビルド時の表が違ってもスロット起動自体は壊れませんが、FAT の `storage` や NVS を名前で探すコードはこの表を前提とします。`storage` FAT パーティションは全プログラムで共有します。ESP-IDF のプログラムでは `CONFIG_PARTITION_TABLE_OFFSET` を既定の `0x8000` のままにしてください。プログラムは実行時にこの位置からパーティション表を読むため、位置が違うとスロットで起動したときにパーティションが見つかりません。
- NVS は設定保存に限定する: NVS はメニューと他のアプリで共有（合計 64 KiB）しており、アプリが容量を使い切るとメニューが Wi-Fi 設定やスロット記録を保存できなくなります（メニューは動き続け、失敗した書き込みをログに残します）。ログや履歴など増え続けるデータは `storage` 上のファイルに置き、NVS には 15 文字以内のアプリ固有の名前空間を使ってください。

同じ環境（pioarduino 55.03.312、Arduino、M5Unified、ArduinoJson）で計測したイメージサイズの目安は次のとおりです。

| 構成 | イメージサイズ |
|---|---|
| 画面表示、IMU、JSON | 0.64 MiB |
| + Wi-Fi、HTTP | 1.24 MiB |
| + BLE | 1.46 MiB |
| + 日本語フォント 1 サイズ（M5GFX `lgfxJapanGothic_24`） | 1.73 MiB |
| 1.9 MiB の日本語フォント（Noto Sans JP）を含む音声チャットアプリ | 3.68 MiB |

PlatformIO のサイズ検査は先頭アプリパーティション（5 MiB）を基準にするため、2 MiB スロット超過の警告は出ません。どのスロットに収まるかは `publish.py` が表示します。

## 既存ウォッチからの移行

パーティション表が変わるため、初回のみ USB で書き込みます。NVS の位置が変わるため、Wi-Fi 設定や BLE ペアリング情報など NVS 内のデータは初期状態になります（設定ページで Wi-Fi を再設定してください）。`storage` FAT パーティションも移動して再フォーマットされるため、バッジ画像は消えます。

```sh
# 任意: 先にフラッシュ全体をバックアップする
uvx esptool --chip esp32s3 --port <PORT> read-flash 0 0x1000000 backup.bin
# スロット、nvs、storage（0x520000〜0xff0000）を消去する
uvx esptool --chip esp32s3 --port <PORT> erase-region 0x520000 0xad0000
# ブートローダー、パーティションテーブル、otadata（起動先 = ota_0）、メニューを書き込む
pio run -d menu -t upload --upload-port <PORT>
```

すでにこのレイアウトのスロットを持ち、NVS だけが `0x9000` にある時計（NVS 移動前のメニュー）では、既存アプリを残したまま移行できます。書き込み前に新しい NVS と `storage` の領域だけを消去してください（`erase-region 0xd20000 0x2d0000`）。スロットの記録はアプリ一覧を読み込んだときに復元されます。

移行後は「Apps」からアプリをインストールするか、`ota_1` へ直接書き込みます。

```sh
uvx esptool --chip esp32s3 --port <PORT> write-flash 0x520000 <app>/.pio/build/<env>/firmware.bin
```

直接書き込んだアプリはアプリ一覧を読み込んで公開済みバージョンと一致するまで `App 1`（mode 0）の 1 項目として表示され、一致すると公開時の名前と起動項目に切り替わります。

## 制限事項

- フル証明書バンドル付き HTTPS と署名検証でメニューが約 76 KB 増えます（`ota_0` 使用率 88.8%）。バンドルの有効期限は確認しないため時刻同期は不要で、イメージの整合性はカタログ署名で確認します。
- 時計が読み込むカタログ JSON の上限は 256 KB（1 アプリ 10 バージョンで約 600 バージョン）です。
- 表示名は ASCII のみ対応しています。アプリ独自のアイコンはまだ使えず、内蔵アイコン（`avatar`、`mac_pad`）または汎用アイコンを使います。時計では、利用者がどのアイコンも変えられます（[アイコンの変更](#アイコンの変更)）。
- 同時に実行できるダウンロードは 1 件です。
- ステージング方式のインストール中は書き込むまでイメージ全体（`ota_1` で最大 4 MB）を PSRAM に保持します。
