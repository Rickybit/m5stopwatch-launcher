# ストアを立てる

[English](self-host.md)

ストアは 2 通りの形で運用できます。どちらも管理するのは同じ git のストアフォルダです。

| | LAN ストア | 公開ストア（Cloudflare Pages） |
|---|---|---|
| 動かすもの | `appstore/server.py`（Python 3.10 以降と git だけ） | `server.py export` で書き出した静的ファイル |
| 時計との通信 | HTTP または HTTPS | HTTPS のみ |
| カタログの署名 | 任意 | 必須 |
| 読み取りの制限 | トークン（`APPSTORE_TOKEN`）で制限できる | 誰でも読める |
| 向いている使い方 | 自分の時計で使う、開発中に試す | ほかの人にアプリを配る |

## LAN ストア

家のサーバーや常時起動している PC で `server.py` を動かします。外部パッケージは要りません。

1. リポジトリの `appstore/` を、サーバーの `~/m5-appstore/` にコピーします。
2. `appstore/` と同じ階層に `.env` を作り、トークンとストアフォルダの場所を書きます。

   ```sh
   cd ~/m5-appstore
   umask 077
   cat > .env <<EOF
   APPSTORE_TOKEN=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
   APPSTORE_ADMIN_TOKEN=$(python3 -c 'import secrets; print(secrets.token_urlsafe(24))')
   APPSTORE_DIR=$HOME/m5-appstore/apps
   EOF
   ```

3. サーバーを起動します。待ち受けるポートは既定で 8770 です。

   ```sh
   python3 appstore/server.py serve
   ```

   常駐させる手順（systemd のユーザーサービス）とファイアウォールの設定は、[仕様の「Ubuntu での起動手順」](spec/app-manager.ja.md#ubuntu-での起動手順) にあります。

4. ビルドするマシンの `.env` に `APPSTORE_URL=http://<サーバーの IP アドレス>:8770` を書き、サーバーの `.env` から 2 つのトークンをコピーします。これで `publish.py` からこのストアに公開できます。
5. 時計の「Custom OTA URL」に `http://<サーバーの IP アドレス>:8770?token=<APPSTORE_TOKEN>` を入力します（[使うストアを切り替える](install.ja.md#使うストアを切り替える)）。

### 注意点

- `APPSTORE_TOKEN` を設定しないと、同じネットワークの誰でもアプリのイメージを取得できます。
- 時計は mDNS などの名前解決ができないため、ストアの URL はホスト名ではなく IP アドレスで指定します。
- LAN のアドレス（`192.168.x.x` などのプライベート IPv4）に限り、時計は平文の HTTP と署名のないカタログを受け付けます。

## 公開ストア（Cloudflare Pages）

ストアを Cloudflare Pages の無料プランに静的サイトとして置きます。独自ドメインは要りません。使うには Cloudflare のアカウントと [wrangler](https://developers.cloudflare.com/workers/wrangler/)（`npx wrangler`）が必要です。

1. 初回だけ、署名鍵を作ります。秘密鍵はリポジトリの外に置き、公開鍵 `appstore/store_keys.pem` はコミットしてランチャーに組み込みます。

   ```sh
   python3 appstore/server.py keygen ~/.config/m5-appstore/signing.pem > appstore/store_keys.pem
   ```

   同じ手順で予備の鍵も作り、公開鍵を `store_keys.pem` の末尾に追記して、秘密鍵はオフラインで保管します。1 本目の鍵が漏れたときは、予備の鍵で署名したカタログで 1 本目を無効にできます。`store_keys.pem` の鍵の順序は変えないでください。

   ```sh
   python3 appstore/server.py keygen <オフラインの場所>/spare.pem >> appstore/store_keys.pem
   ```

2. アプリをストアのフォルダに公開し、ストアを署名付きの静的サイトとして書き出して、デプロイします。

   ```sh
   python3 appstore/publish.py <image> --id hello --store ~/m5-appstore/apps
   python3 appstore/server.py --store ~/m5-appstore/apps export ~/m5-appstore/site --key ~/.config/m5-appstore/signing.pem
   npx wrangler pages deploy ~/m5-appstore/site --project-name <project>
   ```

3. 時計はランチャーに組み込まれた公開鍵でカタログの署名を確かめます。自分の鍵で署名した公開ストアを使うには、その公開鍵を組み込んだランチャーを、次の節の `public_build.py` か、`.env` を使った USB ビルドで作って書き込みます。

書き出しの細かい決まり（古いカタログの拒否、流出検査など）は [仕様の「公開ストア」](spec/app-manager.ja.md#公開ストアcloudflare-pages) に、漏れた鍵の差し替え方は [仕様の「漏れた鍵の差し替え」](spec/app-manager.ja.md#漏れた鍵の差し替え) にあります。

## M5Burner で配布するランチャーを作る

ランチャーを M5Burner で配布する人向けの手順です。

```sh
python3 tools/public_build.py --store-url https://<project>.pages.dev
```

このコマンドは `.env` の個人設定を使わずに、公開ストアの URL と `appstore/store_keys.pem` だけを組み込んだイメージを `dist/stopwatch-menu-<version>.bin` に、リリースの情報を `dist/stopwatch-menu-<version>.json` に書き出します。ビルド後には、`.env` の値、ホームディレクトリのパス、秘密鍵やトークンが入り込んでいないかも検査します。

`<version>` は `git describe` から決まり、ビルド番号はソースのコミット時刻です。そのため git のチェックアウトでビルドし、リリースの前にタグ（`git tag v0.3.0` など）を付けてください。

`.bin` は `0x0` から書き込む 1 つのファイルで、`ota_1` より手前で終わります。M5Burner にアップロードしたバージョンは、公開前に M5Stack の審査を受けます。

M5Burner で公開されたら、リリースをストアで告知します。古いランチャーの時計には、「Apps」に更新の知らせが出ます。

```sh
python3 appstore/server.py --store ~/m5-appstore/apps menu dist/stopwatch-menu-<version>.json
```

このあと、公開ストアを書き出してデプロイします。詳しくは [仕様の「公開ビルドと M5Burner」](spec/app-manager.ja.md#公開ビルドと-m5burner) を参照してください。
