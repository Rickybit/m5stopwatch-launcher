# m5stopwatch-launcher

[English](README.md)

自作のファームウェアを、USB ケーブルにつながずに M5Stack StopWatch へ入れるためのランチャーとアプリストアです。ESP-IDF や Arduino で書いたプログラムは、いくつかの決まりを守ればアプリとして時計に入れられます。アプリは 3 つまで入れておけて、ランチャーから切り替えて起動します。

M5Stack 公式のプロジェクトではありません。

> 開発中です。このリポジトリにはランチャーとストアが入っています。AI エージェントのアプリを別のリポジトリで開発しています。公開したら公開ストアに載せます。

## できること

- ストアに公開した自作ファームウェアを、時計の画面から Wi-Fi でインストール、更新、削除できます。ビルドするたびに時計を USB でつなぎ直す必要はありません。
- アプリを 3 つまで入れて切り替えられます。ランチャー本体とは別に、4 MiB のスロットが 1 つと 2 MiB のスロットが 2 つあります。入れたアプリはランチャーの一覧に並び、選ぶとそのアプリで起動し直します。
- 自分のストアを持てます。ストアは Python と git だけで動きます。家の LAN のサーバーでも、Cloudflare Pages（無料）でも運用でき、どちらを使うかは時計の設定で切り替えられます。
- ランチャーに並ぶアイコンを、スマートフォンにある好きな画像に変えられます。
- 失敗しても戻れます。
  - ダウンロードや検証に失敗しても、スロットに入っていたアプリは残ります。
  - 電源を入れるときにボタン A（黄色）を 3 秒押し続けると、どのアプリからでもランチャーに戻れます。
  - 時計はストアの署名とアプリのハッシュを確かめてから書き込みます。
  - 2 回目以降、M5Burner で「Erase whole flash」をオフにしてランチャーを更新すれば、Wi-Fi 設定や入れたアプリは消えません。

## 目的別の文書

| やりたいこと | 文書 |
|---|---|
| 時計にランチャーを入れ、アプリをインストールする | [導入と使い方](docs/install.ja.md) |
| 自作のファームウェアをアプリにして公開する | [自作ファームウェアをアプリにする](docs/make-apps.ja.md) |
| 自分のストアを立てる（LAN または Cloudflare Pages） | [ストアを立てる](docs/self-host.ja.md) |
| スロット、署名、HTTP API などの詳しい仕組みを知る | [App Manager とアプリストアの仕様](docs/spec/app-manager.ja.md) |

## 仕組み

```
 build machine                  store                                 StopWatch
+---------------------+       +------------------------------+      +------------------------------+
| pio run / idf.py    | ----> | LAN: appstore/server.py      | <--- | launcher (ota_0): Apps       |
| appstore/publish.py |       |  or                          | Wi-Fi| slots: ota_1 4 MiB           |
+---------------------+       | Cloudflare Pages (signed,    |      |        ota_2 2 MiB           |
                              |  static copy of the store)   |      |        ota_3 2 MiB           |
                              +------------------------------+      +------------------------------+
```

- ランチャー（`ota_0`）は M5Stack 公式の StopWatch デモ（[M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo)）に、アプリを管理する「Apps」（App Manager）を加えたものです。
- ストアは公開したアプリの全バージョンを git リポジトリに保存します。Cloudflare Pages にはこのリポジトリから書き出した署名付きの静的サイトを置きます。
- 時計はアプリをいったん PSRAM に受け取り、カタログの署名とアプリの SHA-256 を確かめてからスロットに書き込みます。
- ランチャー自体は USB（M5Burner）でだけ更新します。新しいランチャーが出たことはカタログで告知でき、App Manager に表示されます。漏れた署名鍵も、予備の鍵で署名したカタログで無効にできます（`server.py revoke-key`）。告知も無効化も、USB で書き換えずに時計へ届きます。

## 用語

| 用語 | 意味 |
|---|---|
| ランチャー | `ota_0` に入るメニュー本体。時計の機能（時計、ストップウォッチ、設定など）とアプリの一覧を表示する |
| Apps（App Manager） | ランチャーの中の、アプリを入れたり消したりする画面 |
| スロット | アプリを入れる場所。`ota_1`（4 MiB）、`ota_2`（2 MiB）、`ota_3`（2 MiB）の 3 つ |
| アプリ | スロットに入れる ESP32-S3 のファームウェア |
| ストア | アプリを配る場所。LAN ストア（`appstore/server.py`）と公開ストア（Cloudflare Pages）がある |

## 今の制限

- アプリの大きさは 4 MiB までです。2 MiB を超えるアプリは `ota_1` にしか入りません。
- アプリの表示名は ASCII 文字だけです。アプリは独自のアイコンを持てず、ストアでは内蔵の 3 種類から選びます。時計では、どのアイコンもスマートフォンの画像に変えられます。
- ランチャーは Wi-Fi で自分自身を更新できません。ランチャーの更新には M5Burner か USB を使います。
- そのほかの制限は [仕様の「制限事項」](docs/spec/app-manager.ja.md#制限事項) にあります。

## ランチャーをビルドする

開発者向けの手順です。[PlatformIO](https://platformio.org/)（`pio`）を使います。初回のビルドで pioarduino プラットフォームとメニューのコンポーネントをダウンロードします。

```sh
pio run -d menu -t upload --upload-port <PORT>
```

このコマンドはブートローダー、パーティションテーブル、ランチャーをまとめて書き込みます。純正ファームウェアの時計に初めて書き込むときは、先にスロットなどを消してください。手順は [導入と使い方](docs/install.ja.md#usb-で書き込む) にあります。

ビルド時にリポジトリ直下の `.env`（[`.env.example`](.env.example) を参照）があれば、そこに書いたストアの URL とトークンをランチャーに組み込みます。M5Burner で配布するイメージは `tools/public_build.py` で作ります（[ストアを立てる](docs/self-host.ja.md#m5burner-で配布するランチャーを作る)）。

## クレジットとライセンス

- `menu/` は M5Stack の [M5StopWatch-UserDemo](https://github.com/m5stack/M5StopWatch-UserDemo)（MIT、`menu/LICENSE`）をもとにしています。変更点は [menu/README.ja.md](menu/README.ja.md) にまとめています。
- StopWatch 向けの音声チャットアバター [n-yokomachi/m5-stopwatch-avatar](https://github.com/n-yokomachi/m5-stopwatch-avatar)（MIT）から着想を得ており、`menu/` には一部のコードが残っています。
- そのほかのファイルは MIT License（`LICENSE`）です。ランチャーのイメージに含まれるコンポーネントとフォントは [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) に記載しています。
