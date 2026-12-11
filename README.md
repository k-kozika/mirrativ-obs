# Mirrativ LLStream for OBS

OBS Studio 33 用の配信プラグイン。OBS の映像と音声を H.264 / AAC-LC でエンコードし、Mirrativ の LLStream v1 バイナリメッセージとして WSS で送る。

## ビルドと導入

C++20 コンパイラー、CMake、OBS Studio 33 の libobs と frontend API の開発パッケージ、SIMDe、Qt 6（Widgets、Network、WebSockets、Concurrent）が必要。HTTPS と WSS の実行には Qt の TLS バックエンドが必要。

```sh
cmake -S obs -B obs/build -DCMAKE_BUILD_TYPE=Release
cmake --build obs/build --parallel 4
ctest --test-dir obs/build --output-on-failure
cmake --install obs/build --prefix "${XDG_DATA_HOME:-$HOME/.local/share}/obs-studio/plugins"
```

SIMDe をソースから用意した場合は、configure 時に `-DSIMDe_INCLUDE_DIR=/path/to/simde` で `simde/x86/sse2.h` を含むルートを指定できる。

## 配信する

1. OBS を再起動すると、プラグインの初回起動時に **Mirrativ** ドックが自動で開く。閉じたドックはドックメニューから開ける。OBS の配信エンコーダーとして H.264 と AAC を選んでおく。
2. 自分のログインセッションの Cookie `mr_id` の値を **MR_ID** に入力する。入力確定時に認証して配信枠を用意する。**保存** を押すと、次回から自動で入力される。
3. タイトルを入力し、画質を選ぶ。既定は画素数、fps、映像・音声ビットレートの順で最高の候補。
4. **配信開始** を押す。現在の OBS 配信サービスが Mirrativ に切り替わる。停止はドックと OBS 標準ボタンのどちらからでも行える。

コメントを見るには、ドックメニューから **Mirrativ コメント** を開く。

OBS の映像設定には選択 fps またはその整数倍が必要（例として 60 fps から 60・30・20・15 fps を出力できる）。Android の画質では音声設定に 44.1 kHz・モノラルが必要。配信とエンコーダーを共有する録画が先に動いている場合は、停止してから開始する。
