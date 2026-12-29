[English version](README.md)

# DV3000Client

**ThumbDV**(AMBE3000)USBドングルを使用する、デジタル音声無線のリフレクター・
ネットワーク向けの、Linux と macOS 用デスクトップクライアントです:

- **D-Star**: DExtra(XLX・XRF リフレクター)と DPlus(REF リフレクター・DPlus
  レピーターゲートウェイ)
- **DMR**: 2つのネットワークに対応 — **BrandMeister**(Open DMR Terminal プロトコル
  経由)と **TGIF**(Homebrew/MMDVM プロトコル経由)
- **YSF**(Yaesu System Fusion)リフレクター(DN モード)

本クライアントにソフトウェア・ボコーダーは含まれていません。AMBEのエンコード/デコード
はすべて ThumbDV ハードウェアがシリアル経由(同梱の `serialDV` ライブラリ経由)で行う
ため、送信・受信のいずれにもドングルが必要です。または, [xombe-stick](https://github.com/x0rro/xombe-stick)もJF2ANHによってテストされ問題なく使えているとのことです。

アプリは無線機のようなレイアウトの1つのウィンドウです。**D-STAR / DMR / YSF** の
切り替えでモードを選び、サイドバーに接続先とお気に入り、ディスプレイに送信中の局を
表示し、その隣に Last Heard があります。Linux 版は Qt6 GUI(`dv3kclient`)、macOS 版は
ネイティブの SwiftUI アプリで、どちらも同じ C++ のプロトコル・オーディオ部分で動きます。
このリポジトリではほかにいくつかのコマンドラインテストツールもビルドされます(下記参照)。

**ダウンロード:** x86_64 の PC 用と 64 ビット版 Raspberry Pi 用のビルド済み `.deb` と AppImage、Apple シリコン搭載 Mac 用の macOS アプリは
<https://keit.github.io/DV3000Client/> から、セットアップ手順は
[はじめに](https://keit.github.io/DV3000Client/ja/getting-started.html) にあります。
Debian、Ubuntu、Raspberry Pi OS では [keit APT リポジトリ](https://keit.github.io/apt/) からインストールすることもでき、その場合はシステム更新で新しいバージョンが届きます。この README の以降の内容はソースからのビルドについてです。

## 機能

- **D-STAR:** XLX・XRF・REF リフレクターと DPlus レピーターゲートウェイの検索
  (ディレクトリをリアルタイム取得)、モジュール選択(**All modules** でリフレクターや
  レピーター全体をモニター)、接続/切断、PTT送信、TX メッセージ、直近に受信したヘッダー、
  各局のモジュールと TX メッセージ付きの Last Heard(受信履歴)一覧。
- **DMR:** ネットワーク選択(BrandMeister または TGIF)、そのネットワーク用の
  トークグループ検索、グループコール(BrandMeister ではプライベートコールも可)、
  ネットワークごとのお気に入りリスト、BrandMeister でのトークグループスキャン、
  コールサインとトークグループ名を解決した Last Heard 一覧。BrandMeister では
  **Connect** で選んだトークグループを購読するので、先に送信する必要はありません。
- **YSF:** YSF リフレクターの検索(ディレクトリをリアルタイム取得。名前やリフレ
  クター番号でも入力可)、接続/切断、PTT送信、ルームのあるリフレクター用の DG-ID 設定、
  お気に入り、各局のゲートウェイ・DG-ID・モード付きの Last Heard 一覧。
- **音量:** PTT の下にマイク/スピーカーのスライダーとレベルメーターがあり、交信中
  でも調整できます。**Auto level** で局ごとの音量差を自動で揃え、**Record** で受信音声を
  録音できます(下記参照)。
- **設定:** コールサイン/DMR ID、DMR ネットワークごとのサーバーとパスワード、オー
  ディオ入出力デバイス(出力用のテスト音、入力用のライブレベルメーター付きテストボタ
  ン)、ThumbDV のシリアルデバイス。
- ディレクトリデータ(リフレクター、トークグループ、DMR ID)はディスクにキャッシュさ
  れ、最短でも24時間ごとに更新されます。

## 動作要件

- Linux(Ubuntu上で開発。Raspberry Pi でも動作実績あり)、または macOS 14 Sonoma
  以降([macOS](#macos) 参照)
- ThumbDV USBドングル(本機に直接接続するか、
  [AMBEServer 3000](https://www.pa7lim.nl/ambeserver-3000-for-linux/) を動かす
  別の機体(Raspberry Piなど)に接続し、UDP経由で利用)
- マイクとスピーカー用の ALSA サウンドデバイス(USBヘッドセットで問題なく動作)
- C++17 対応コンパイラ、CMake 3.17 以上、pkg-config
- ALSA 開発用ヘッダー
- Qt6 Widgets 開発用ファイル(GUIを使う場合のみ必要)

Ubuntu/Debian の場合:

```sh
sudo apt install build-essential cmake pkg-config git libasound2-dev qt6-base-dev
```

Qt6 が見つからない場合、CMake は GUI をスキップしコマンドラインツールのみをビルドします。

## ビルド

このリポジトリは git サブモジュール(`serialDV` と `xlxd`)を使用しているため、
`--recurse-submodules` を付けてクローンしてください。

```sh
git clone --recurse-submodules git@github.com:keit/DV3000Client.git
cd DV3000Client

cmake -S . -B build
cmake --build build -j"$(nproc)"
```

サブモジュールなしで既にクローン済みの場合:

```sh
git submodule update --init --recursive
```

ビルドすると `build/` 以下に次のバイナリが生成されます:

| バイナリ             | 用途                                                                         |
| -------------------- | ---------------------------------------------------------------------------- |
| `dv3kclient`         | Qt GUI 本体(D-STAR・DMR・YSF)                                               |
| `dextra_test`        | コマンドライン版 DExtra クライアント(ライブ音声モード対応)                   |
| `dplus_test`         | コマンドライン版 DPlus クライアント(受信して全ストリームをログに記録)        |
| `ysf_test`           | コマンドライン版 YSF クライアント(リフレクター一覧、受信、WAV の送信)        |
| `dmr_test`           | Homebrew/MMDVM マスター(TGIF など)向けコマンドライン版 DMR クライアント      |
| `odt_test`           | コマンドライン版 BrandMeister Open DMR Terminal クライアント(ライブ音声対応) |
| `roundtrip_test`     | ThumbDV を通した PCM→AMBE→PCM のラウンドトリップテスト                       |
| `xlx_directory_test` | XLX リフレクターディレクトリを取得して表示                                   |

## 初回セットアップ

**シリアルデバイスへのアクセス。** ThumbDV はシリアルデバイスとして認識されます。デバ
イスを所有するグループに自分自身を追加し、一度ログアウトしてから再度ログインしてくだ
さい:

```sh
sudo usermod -aG dialout "$USER"
```

固定のデバイスパスを確認します(この値を設定画面に入力します):

```sh
ls -la /dev/serial/by-id
```

**FTDI レイテンシタイマー。** ThumbDV は FTDI チップを使用しており、デフォルトの
16msのレイテンシタイマーが音声のグリッチ(再生のアンダーラン、バックログの増大)を
引き起こします。DV3K Client は同じマシンに接続された ThumbDV を開くたびに自分で
1ms に設定しようとし、それができなかった場合はウィンドウ上部に黄色い警告を表示します。
**下の udev ルールが必要なのは、この警告が表示された場合だけです。**
ThumbDV を AMBEServer 経由で使っている場合は、DV3K Client を動かすマシンではなく、
AMBEServer を動かしているマシンにルールを設定してください。恒久的に1msに設定するには:

```sh
echo 'ACTION=="add", SUBSYSTEM=="usb-serial", DRIVER=="ftdi_sio", ATTR{latency_timer}="1"' \
  | sudo tee /etc/udev/rules.d/99-ftdi-latency.rules
sudo udevadm control --reload-rules
sudo udevadm trigger
```

設定後はドングルを一度抜き差ししてください。以下で確認できます:

```sh
cat /sys/bus/usb-serial/devices/ttyUSB0/latency_timer   # 1 と表示されればOK
```

**Wi-Fi の省電力機能。** Wi-Fi でネットワークに接続している機体では、しばらく通信が
なかった後に通信が始まると(PTT を押した瞬間がまさにこれです)、省電力機能がパケット
を 100ms 以上保留することがあります。ThumbDV を AMBEServer 経由で使う場合、これによ
り送信・受信の音声が途切れるため、両端で省電力機能をオフにしてください。現在の状態は
`iw dev <インターフェース名> get power_save` で確認できます(インターフェース名は
`iw dev` で確認)。`iw` が入っていない場合(Raspberry Pi OS)は `/sbin/iwconfig` で確認
し、`Power Management:off` と表示されれば OK です。

_Pi-Star:_ インターフェースはカーネル名の `wlan0` のままで、NetworkManager も使われて
いないため、udev ルールで設定できます:

```sh
echo 'ACTION=="add", SUBSYSTEM=="net", KERNEL=="wlan*", RUN+="/sbin/iw dev $env{INTERFACE} set power_save off"' \
  | sudo tee /etc/udev/rules.d/70-wifi-powersave-off.rules
sudo reboot
```

_Ubuntu、Raspberry Pi OS(Bookworm 以降)など NetworkManager を使うシステム:_ 上記の
udev ルールはここでは効きません(Raspberry Pi OS には `iw` も入っていません)。Ubuntu
では、ルールのコマンドが実行される前にインターフェース名が変更され(例: `wlan0`
→ `wlp1s0`)、さらに接続時に NetworkManager が省電力機能を再びオンにするためです
(Ubuntu には `default-wifi-powersave-on.conf` が同梱されています)。代わりに
NetworkManager の設定で上書きします。最後に読み込まれたファイルが優先されるため、ファ
イル名は `default-...` より後に並ぶものにしてください:

```sh
printf '[connection]\nwifi.powersave = 2\n' \
  | sudo tee /etc/NetworkManager/conf.d/wifi-powersave-off.conf
sudo systemctl restart NetworkManager
```

**バックグラウンドの Wi-Fi スキャン。** これは ThumbDV を別機体(AMBEServer)で
使い、DV3K Client を動かす機器から Wi-Fi 経由で接続している場合にのみ関係します。ローカルのシリアル
接続の ThumbDV や有線接続では影響ありません。Wi-Fi カードは数分おきに全チャンネルを
スキャンし、その間約9秒間、無線が接続中のネットワークのチャンネルから離れます。その
間、AMBEServer からの応答はすべて約150ms 遅れ(1フレームの許容時間を大きく超えます)、
受信中は数分おきに約10〜20秒間音声が途切れます。短いテストはスキャンの合間に収まりや
すく、問題なく見えることがあります。GNOME/NetworkManager のデスクトップでは、このス
キャンを起こすものが2つあり(それぞれ約5分ごと)、両方を止める必要があります。
Raspberry Pi OS では2つ目だけが該当し(geoclue はありません)、2〜3分ごとに約3秒ずつ
チャンネルから離れます:

1. _位置情報サービス(geoclue)_。現在地を調べるためにスキャンします。位置情報サー
   ビスをオフにしてください(設定 > プライバシーとセキュリティ > 位置情報サービス、
   または下記のコマンド)。この設定はユーザーごとに保存され、再起動後も有効です。代
   わりに位置情報を使う機能は使えなくなります(例: 夜間モードの「日没から日の出まで」
   の自動スケジュール。手動スケジュールに切り替えてください)。

   ```sh
   gsettings set org.gnome.system.location enabled false
   ```

2. _NetworkManager のローミング用スキャン_。より良いアクセスポイントを探すためのも
   のです。接続を現在使っているアクセスポイント(BSSID)に固定すると止まります。代わ
   りに機器が自動で別のアクセスポイントに移らなくなります。置き場所が変わらない機器なら
   メッシュネットワークでも問題ありませんが、そのアクセスポイントの電波が届かない場所へ
   移す前には固定を解除してください(`802-11-wireless.bssid ""`)。解除しないと Wi-Fi に
   接続できなくなります。移動後に新しいアクセスポイントに固定し直してください。持ち歩く
   ノート PC は固定しない方がよいでしょう。`MyWiFi` は自分の接続名に置き換えてください
   (`nmcli connection show` で確認):

   ```sh
   iw dev wlp1s0 link | head -1    # Ubuntu: "Connected to xx:xx:xx:xx:xx:xx"
   /sbin/iwconfig wlan0 | grep "Access Point"    # Raspberry Pi OS
   sudo nmcli connection modify MyWiFi 802-11-wireless.bssid xx:xx:xx:xx:xx:xx
   sudo nmcli connection up MyWiFi
   ```

全チャンネルのスキャンが止まったか確認するには、数分間監視します(Ubuntu の場合。
Raspberry Pi OS には `iw` が入っていません)。全チャンネルのスキャ
ンでは `scan finished` の行に多数の周波数が並びます。自分のチャンネル(周波数1つ)だ
けの短いスキャンは問題ありません。

```sh
iw event -t | grep scan
```

## アプリケーションの起動

```sh
./build/dv3kclient
```

デスクトップのアプリケーションランチャー(GNOME、KDE など)から起動したい場合は、
次のスクリプトで現在のユーザー用にアイコン付きのランチャー項目を追加できます。この
リポジトリの `build/dv3kclient` を指すため、リポジトリを移動した場合は再実行してくださ
い。`--uninstall` で削除できます。

```sh
./scripts/install-desktop-entry.sh
```

1. **ファイル > 設定...** を開き、以下を入力します:
   - **General(一般):** D-Star のコールサイン、モジュールサフィックス、TX メッセージ
     (任意。[D-Star: REF リフレクターと DPlus ゲートウェイ](#d-star-ref-リフレクターと-dplus-ゲートウェイ)参照)。DMR用にはDMR ID、
     続いてネットワークごとの項目。_DMR network_ ボックスで **BrandMeister** または
     **TGIF** を選び、それぞれの項目を表示・編集します。両方入力しても構いません —
     サーバーとパスワードが設定されているネットワークのみが DMR の **Network** 欄に表示されます。
     TGIF にはさらに ID サフィックスと位置情報/説明/URLの項目があります。(周波数・
     カラーコード・タイムスロットはRF専用のためソースコード側に固定値として埋め込ま
     れており、設定項目にはありません。)
   - **Devices(デバイス):** オーディオの入力・出力デバイス(**Test** ボタンで正しい
     デバイスを選べているか確認できます)と ThumbDV(ローカルのシリアルデバイス、また
     はネットワークのホストとポート — 詳細は下記)。
2. サイドバー上部の **D-STAR / DMR / YSF** の切り替えでモードを選びます(接続中は
   切り替えられません)。
3. **D-STAR:** リフレクターを選び、モジュールを選択して **Connect** をクリックします。
4. **DMR:** **Network** を選び、トークグループを選択または入力して **Connect** を
   クリックします([DMR に関する補足](#dmr-に関する補足)参照)。
5. **YSF:** リフレクターを選び(ルームのあるリフレクターでは DG-ID も設定。
   [YSF](#ysf) 参照)、**Connect** をクリックします。
6. **PTT to send** は送信のON/OFFを切り替えます(クリックするか、テキスト欄にフォー
   カスがない状態でスペースキーを押します)。

選択欄の隣の **☆** で、選んでいるものを **Favourites**(お気に入り)に追加できます
(もう一度クリックで削除)。お気に入りをクリックすると、それを選び直せます。

接続中は設定を変更できません。

### D-Star: REF リフレクターと DPlus ゲートウェイ

REF リフレクターと DPlus レピーターゲートウェイ(レピーター自身のコールサイン、例:
`ZL2VH`)は XLX・XRF と同じリフレクター一覧に、_DPlus reflector_ / _DPlus gateway_
と表示されます。DV Dongle やホットスポットが REF に使う DPlus プロトコルで接続し、
次の点が異なります:

- **コールサインが D-Star に登録済みである必要があります**(どのゲートウェイでも必要な
  US Trust/ircDDB の登録)。接続時にまず DPlus の認証サーバーにログインします。REF
  リフレクターとゲートウェイの一覧もこのログインで取得するため、コールサインを設定する
  と一覧に表示されます。
- **モジュールサフィックス:** ホットスポットと同様に、コールサインに _Module suffix_
  の文字を付けた名前(例: `ZL2MIM P`)でログインし、送信します。DPlus サーバーには
  同じ名前で1つしかログインできないため、同時にリンクしているほかの無線機やホットス
  ポットが使っていない文字を選んでください。その名前がすでに接続中(ホットスポット、
  無線機のターミナルモードやレピーターモニターなど)の場合は、その旨のメッセージを表示
  して接続できません。また、文字は登録済みの D-Star ターミナルのいずれかである必要が
  あります。そうでない場合は受信専用のログインとなり、ステータス欄に _listen only_ と
  表示されます。
- **All modules** は無線機のレピーターモニターのように、どのモジュールでも先に始まった
  送信を再生し、全モジュールの局を Last Heard に表示します。受信専用なので、送信する
  にはモジュールを選んでください。
- レピーターゲートウェイが転送するのは CQ(UR `CQCQCQ`)だけです。UR にコールサイン
  や `/ZL2VH C` を設定して特定の宛先へ送っている局の音声は DPlus 利用者には送られない
  ため、聞こえません。

### YSF

YSF モードは、Yaesu System Fusion のホットスポットやゲートウェイが使うネットワークである
YSF リフレクターに、公開リフレクター一覧から選んで接続します。コールサインは設定のもの
を使い、ほかに設定は不要です。

- **DN モードのみ:** Fusion 無線機の既定は DN(デジタルナロー)で、アプリが ThumbDV で
  再生・送信するのもこのモードです。VW(フルレート音声)で送信している局も Last Heard
  には表示されますが、「not played」(再生なし)と表示されます。
- **DG-ID とルーム:** 一般の YSF リフレクターは DG-ID(Digital Group ID、00〜99)を
  使わないので 00 のままで構いません。ルームのあるリフレクター(YCS サーバーや
  JAPANLINK など)では DG-ID でルームを選びます。接続すると前回のルームに戻り、送信
  (キーアップ)すると DG-ID 欄のルームに移ります。JAPANLINK では 00 はウェルカムルーム
  です。アプリはリフレクターごとに最後に使った DG-ID を覚えていて、リフレクターを選ぶと
  DG-ID 欄に設定するので、最初の送信で今いるルームから移動してしまうことはありません。
- **テスト:** YSF パロットは送信した音声を返してくれます。ES-PARROT-QB(`00074` と
  入力)が便利です。

### 別システム上の ThumbDV(AMBEServer 3000)

ローカルのシリアルデバイスの代わりに、ドングルを Raspberry Pi(または任意の Linux
機)に接続し、PA7LIM 氏の AMBEServer 3000 を動かして UDP にブリッジすることもできま
す。**設定 > Devices** で ThumbDV を **Network (AMBEServer 3000)** に設定し、ホスト
名または IPv4 アドレスとポート(デフォルト 2460)を入力、**Test** を押してサーバー
から応答があるか確認してください。

- AMBEServer に同時に接続できるクライアントは1つだけです。GUIクライアントとコマンドラインツール
  を同じサーバーに対して同時に実行しないでください。接続中の GUI は使っていなくても受信した
  音声をデコードするため1つと数えます。同じサーバーを使うほかの機器では **Disconnect**
  してください。
- 20msごとの音声フレームはそれぞれUDPのラウンドトリップになるため、有線LANが最適で
  す。Wi-Fiを使う場合は両端で省電力機能をオフにし、この PC のバックグラウンドスキャン
  も止めてください([初回セットアップ](#初回セットアップ)の _Wi-Fi の省電力機能_ と
  _バックグラウンドの Wi-Fi スキャン_ を参照)。応答が100msを超えた場合はロストとして扱
  われます。
- コマンドラインツールもシリアルデバイスの代わりに同じ形式を指定できます。例:
  `./build/roundtrip_test 192.168.1.20:2460 in.raw out.raw`
- **Raspberry Pi の USB ストール。** Pi 3B+ では ThumbDV の USB 接続がときどきストー
  ルし、Pi に
  `ftdi_sio ttyUSB0: usb_serial_generic_read_bulk_callback - urb stopped: -32`
  と記録されます(`dmesg -T | grep "urb stopped"` で確認)。AMBEServer はポートを開き
  直さないため、以後まったく応答しなくなります。GUIクライアントのログは
  `getResponse: cannot get response` で埋まり、AMBEServer を再起動するまで何も聞こえ
  ません。`scripts/pi-star/` にはカーネルログを監視し、このストールが出たら
  AMBEServer を再起動する小さなウォッチドッグサービスがあります。これにより失うのは1〜
  2秒の音声だけになります。このディレクトリを Pi にコピーして次を実行してください:

  ```sh
  sudo ./install-ambeserver-watchdog.sh
  ```

  サービス名が `ambeserver` であることを前提としています(異なる場合はユニットファイ
  ルで `AMBESERVER_SERVICE` を設定してください)。Pi-Star の読み取り専用ルートファイル
  システムはインストール中だけ書き込み可能にします。再起動の記録は
  `journalctl -u ambeserver-watchdog` で確認できます。

### DMR に関する補足

- DMR ID は登録済みのIDです。各ネットワークはそれぞれ独自の認証情報を必要とします —
  BrandMeister は SelfCare で設定した **Hotspot Security** パスワード(アカウントの
  パスワードではありません)、TGIF は TGIF アカウントのセキュリティページで生成される
  **Hotspot Security Key**(16桁)。
- サーバー欄はホスト名のみを入力します。ポートはネットワークごとに固定(TGIF の
  Homebrew は 62031、BrandMeister の Open DMR Terminal は 54006)なので追加しないで
  ください。BrandMeister のサーバー欄は BrandMeister から取得しキャッシュした(1日
  有効)マスター一覧のドロップダウン(「AU 5051」「DE 2621」など)です。
  `3101.master.brandmeister.network` のようにホスト名を直接入力することもできます。
- **BrandMeister(Open DMR Terminal)** は購読(subscribe)しているトークグループの
  音声のみを受信します。**Connect** で欄のトークグループを購読し、接続中に別のトーク
  グループを選ぶと(一覧から、お気に入りから、Last Heard の通話から、または番号を入力
  して Return)購読がそちらに移ります。購読中のトークグループはディスプレイの
  _Talkgroup_ 行に表示されます。TG 4000 で購読を解除でき、切断時には自動的に購読解除
  されます。**プライベートコール**(例: Parrot エコーテスト、ID 9990)を行う場合は
  **Private call** にチェックを入れてください。この場合トークグループ欄は宛先のDMR ID
  になります。Last Heard で自分宛てのプライベートコールをダブルクリックすると、その
  送信者への返信の準備ができます。
- 接続中に **ネットワークを変更** すると、切断して新しいネットワークに接続し直します
  (Linux 版。macOS 版では先に切断してください)。
- **スキャン**(BrandMeister): スキャンしたいお気に入りのトークグループにチェックを
  入れて **Scan** を押すと(ボタン表示は **Scanning** に変わります)、それらをまとめて
  受信できます。BrandMeister は一度に1つの通話だけを送ってくるので、音声は重なりません。
  意図しないトークグループで送信しないよう、スキャン中は PTT が無効になります。応答する
  ときは **Scanning** をもう一度押すと、スキャン中に最後に聞いた通話のトークグループ
  (何も聞いていなければスキャン前のもの)を購読し、そのまま PTT で送信できます。Last Heard の通話をダブルクリックすると、
  その通話のトークグループで同じことができます。
- **TGIF(Homebrew)** には購読という概念がなく、最後に送信したトークグループの音声
  が聞こえます。新しいトークグループに参加するには一度送信してください(ステータス行
  にもそう表示されます)。そのトークグループはディスプレイの _Talkgroup_ 行に表示され
  ます。TGIF は切断後もしばらくそのトークグループを ID に結び付けたままにするため、
  再接続するとまた聞こえることがあります。Linux 版では、接続中に別のネットワークに
  切り替えると先に解除します。TG 4000 はトラフィックを流さない「待機場所」で、「None」と表示されます。TGIF はプライベートコー
  ルに対応していないためチェックボックスは無効になっています。テストには TG 9990 ま
  たは 31000(Parrot)への **グループコール** を使用してください。
- **DMR ID サフィックス(TGIF)**: 同じ DMR ID の別のホットスポットと並行してこのク
  ライアントを動かす場合は、2桁のサフィックスを入力してください。これが付加されて一
  意な9桁のID(TGIFの「ESSID」)になります。空欄のままにするとそのままの7桁のIDが
  使われます。
- トークグループ番号の意味はネットワークごとに異なるため、トークグループ一覧とお気
  に入りはネットワークごとに個別に管理されます。

### GUIクライアント が書き込むファイル

`~/.config/DV3000Client/` 以下に格納されます:

| ファイル                   | 内容                                                             |
| -------------------------- | ---------------------------------------------------------------- |
| `settings.json`            | 設定内容(DMRホットスポットのパスワードを平文で含みます)          |
| `dmr_favourites.json`      | BrandMeister のお気に入りリスト                                  |
| `dstar_favourites.json`    | D-Star のお気に入り(リフレクター + モジュールまたは全モジュール) |
| `dmr_favourites_tgif.json` | TGIF のお気に入りリスト                                          |
| `ysf_favourites.json`      | YSF のお気に入り(リフレクター名)                                 |
| `ysf_dgids.json`           | YSF リフレクターごとに最後に使った DG-ID                         |
| `dv3000client.log`         | ログファイル(**Help > Log File Location...** からも開けます)     |
| `cache/`                   | リフレクター・トークグループ・DMR ID ディレクトリのキャッシュ    |

**独自のリフレクター定義。** ディレクトリとは別のアドレスで XLX/XRF リフレクターに接続
したい場合(自分のリフレクターに、そのネットワーク内からプライベートアドレスで接続する
など)や、ディレクトリにないリフレクターを使う場合は、ディレクトリと同じ形式で
`~/.config/DV3000Client/reflectors.xml` を作成します。同じ名前のエントリはディレクトリの
リフレクターを置き換え、それ以外は追加されます。`<lastip>` にはホスト名も使えます。
`<country>` と `<comment>` は省略できます。起動時に読み込まれ、一覧では
「(reflectors.xml)」と表示されます。

```xml
<reflectorlist>
  <reflector>
    <name>XLX307</name>
    <lastip>192.168.1.50</lastip>
    <comment>自宅</comment>
  </reflector>
</reflectorlist>
```

YSF リフレクターも同様に、`~/.config/DV3000Client/ysf_reflectors.txt` に YSF リストと
同じ形式(Pi-Star の `YSF_Hosts.txt`)で書きます。番号・名前・説明・アドレス(ホスト名も可)・
ポートをそれぞれ `;` で区切ります。`#` で始まる行はコメントです。一覧では
「(ysf_reflectors.txt)」と表示されます。

```
# 番号;名前;説明;アドレス;ポート;
99999;MY-YSF;自宅;192.168.1.60;42000;
```

既存のエントリーを元にする場合は、アプリがキャッシュしているディレクトリからコピーできます:
`~/.config/DV3000Client/cache/reflectors.cache`(XML。`<reflector>` ブロックごとコピー)と
`cache/ysf_hosts.cache`(1 行ずつコピー)。コピー先は上記のファイルです。キャッシュ自体を
編集しても、次の更新で上書きされます。macOS 版では、この 2 つのファイルを
`~/Library/Application Support/DV3K Client/` に置きます(**File > Open Local Reflectors
Folder** で開けます。**File > Reload Local Reflectors** で再起動せずに読み直せます)。
キャッシュは `~/Library/Caches/DV3KClient/xlx_reflectors.xml` と `ysf_hosts.txt` です。
自分で書く YSF のファイル名は `ysf_reflectors.txt` のままなので注意してください。

Speaker 欄の **Record** ボタンで、受信音声を WAV ファイルとして `~/Music/DV3K Client/` に
保存できます。ファイル名は日時と接続先です(**File > Open Recordings Folder** で開けます)。
自分の送信音声は含まれません。

## macOS

macOS アプリには Apple シリコン(M1 以降)搭載の Mac と macOS 14 Sonoma 以降が必要
です。モード・表記・ウィンドウは Linux 版と同じです。

**リリース版のインストール。** [リリースページ](https://github.com/keit/DV3000Client/releases)
から `DV3KClient-macOS-arm64.zip` をダウンロードして展開し、**DV3K Client** を
**アプリケーション** フォルダにドラッグします。このアプリは Apple に登録されていない
(有料の開発者メンバーシップが必要なため)ので、初めて開くときに macOS がマルウェアの
確認ができないと表示します。**完了** をクリックし、**システム設定 › プライバシーと
セキュリティ** を開いて、DV3K Client についてのメッセージまでスクロールし **このまま
開く** をクリックしてください。この操作はバージョンごとに1回だけです。

**自分でビルドする** には Xcode 16 以降(またはそのコマンドラインツール)と、Linux と
同じくサブモジュールが必要です。スクリプトはリリースビルドを作って `DV3K Client.app`
にまとめ、署名します。`--install` を付けると /Applications にコピーします。自分で
ビルドしたアプリは、上の警告なしで開けます。

```sh
git clone --recurse-submodules https://github.com/keit/DV3000Client.git
cd DV3000Client
macos/build-app.sh --install
```

Linux 版との違い:

- **ThumbDV:** **DV3K Client › 設定... › Devices** で選びます(`/dev/cu.usbserial-...`
  として表示されます)。グループへの追加や udev ルールは不要で、FTDI レイテンシタイマー
  はアプリが自分で設定します。AMBEServer は Linux と同じように使えます。
- **マイク:** macOS に聞かれたらアクセスを許可してください。許可しなかった場合は、
  **システム設定 › プライバシーとセキュリティ › マイク** で DV3K Client をオンにします。
- **ファイル:** 設定はアプリの環境設定に保存されます(`defaults read DV3KClient`)。
  ログは `~/Library/Logs/DV3K Client/dv3kclient.log`(**ヘルプ › Log File Location...**)、
  録音は `~/Music/DV3K Client/` に保存され、ローカルのリフレクターファイルについては
  [GUIクライアント が書き込むファイル](#guiクライアント-が書き込むファイル) を参照
  してください。

## コマンドラインツール

使用例です。引数なしで実行すると使い方が表示されます。

```sh
# D-Star: モジュールBでリフレクターにリンクし、オーディオデバイスでライブ動作させる
./build/dextra_test <reflector-ip> B /dev/serial/by-id/<thumbdv> live plughw:1,0 plughw:1,0

# D-Star DPlus: "<callsign> P" としてログインし、REF001 の全モジュールのストリームを
# デコードせずにログに記録する(ThumbDV もオーディオデバイスも不要)
./build/dplus_test <callsign>/P REF001 none none all

# YSF: "parrot" を含むリフレクターを一覧表示し、受信した音声を WAV ファイルに保存する。
# --tx を付けると、先に録音(8 kHz 16ビット モノラルの WAV)を送信する
./build/ysf_test --list parrot
./build/ysf_test <callsign> 00074 /dev/serial/by-id/<thumbdv> heard.wav --tx myvoice.wav

# DMR(Homebrew、例: TGIF): ログインし Parrot(TG 9990へのグループコール)へ短い
# テスト送信を行う。20秒間接続を維持する。パスワードに "-" を指定すると
# $DMR_PASSWORD から読み込むため、シェル履歴には残らない。
read -s "DMR_PASSWORD?TGIF Hotspot Security Key: "; export DMR_PASSWORD
./build/dmr_test --suffix 01 tgif.network 62031 <dmrId> - <callsign> 20 9990

# DMR(BrandMeister Open DMR Terminal): 実際のオーディオで接続し、TG 9990(パロット TG)に接続、エコーテストを行う。
./build/odt_test <master-host> <dmrId> "$PASSWORD" /dev/serial/by-id/<thumbdv> plughw:1,0 plughw:0,0 9990 private
```

```sh
# BrandMeisterのマスターサーバーのリストは以下のURLを参照
https://brandmeister.network/#/masters
```

```sh
# aplay & arecordを使って、ALSAデバイス・ネームを表示できます。
aplay -l
arecord -l
```

### ローカルテスト用リフレクター

パブリックネットワークに触れずに D-Star をテストするには、同梱のサブモジュールから
ローカルの `xlxd` リフレクターをビルド・実行します:

```sh
./scripts/run-test-xlxd.sh XLX999 127.0.0.1     # 別の機体からアクセスする場合は 0.0.0.0 で待ち受ける
```

`xlxd` は無改変のまま同梱されており、ビルド時にスクリプトがローカルテスト用の小さな
パッチ(`scripts/xlxd-local-test.patch`)を適用します。

## プロジェクト構成

```
src/                  各プロトコルのクライアント、オーディオ、DMR音声/FEC、CLIツール
src/gui/              Qt GUI(メインウィンドウ、D-STAR・DMR・YSF の各ページ、設定)
macos/                macOS アプリ: SwiftUI のフロントエンド、C++ ブリッジ、アプリバンドル作成スクリプト
Package.swift         macOS 版のビルド(SwiftPM)。共通の C++ 部分をコンパイル
data/                 リフレクター一覧のフォールバック用静的データ
resources/            アプリケーションアイコン(1024px の原画から生成)と Qt リソースファイル
scripts/              ローカル xlxd テストリフレクター用スクリプト、ランチャー登録
scripts/pi-star/      Pi-Star / Raspberry Pi 用の AMBEServer ウォッチドッグ
third_party/serialDV  ThumbDV/AMBE3000用シリアルドライバー(フォーク、サブモジュール)
third_party/xlxd      xlxd のリファレンスコード(サブモジュール。DMR・YSF のFECコードを再利用)
```

## 謝辞

- [serialDV](https://github.com/f4exb/serialDV)(F4EXB 氏作) — ThumbDV のシリアル
  インターフェース(本リポジトリではフォーク版を使用)
- [xlxd](https://github.com/LX3JL/xlxd)(LX3JL 氏作) — D-Star/DMR/YSF 関連コードはプロ
  トコル実装の参考にし、FECルーチンは再利用しています

## ライセンス

本プロジェクトは GNU General Public License v3.0(GPLv3)のもとで公開されています。
詳細は [LICENSE](LICENSE) ファイルを参照してください。`serialDV`(GPLv3)のコードと、
`xlxd` の DMR FEC エンコーダー(GPLv2 以降)を含んでいます。xlxd の GPLv2 限定の
`cutils` ヘルパーは使用せず、`src/dmr_fec` に独自の実装を用意しています。
