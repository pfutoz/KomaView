# KomaView

Windows 向けの超高速・高安定・多段アーカイブ対応・PDF対応・DirectML AI 超解像 漫画/画像ビューワー（C++20 + DirectX 12 + Dear ImGui）。

## ダウンロード (最新版 v1.3.0)

- **Windows インストーラ (推奨)**: [KomaView-Setup-x64.exe](https://github.com/pfutoz/KomaView/releases/latest/download/KomaView-Setup-x64.exe)
- **ポータブル版 (解凍して即起動)**: [KomaView-Portable-x64.zip](https://github.com/pfutoz/KomaView/releases/latest/download/KomaView-Portable-x64.zip)
- **リリース一覧**: https://github.com/pfutoz/KomaView/releases

## インストール・アップデート方法

### Windows インストーラ版（推奨）
1. [KomaView-Setup-x64.exe](https://github.com/pfutoz/KomaView/releases/latest/download/KomaView-Setup-x64.exe) をダウンロードして実行します（管理者権限不要でユーザー領域へインストール可能）。
2. インストール時にオプションで以下を有効化できます：
   - デスクトップショートカット作成
   - エクスプローラーの右クリックメニューに「**KomaView で開く**」を追加（フォルダ / PDF / ZIP / RAR / 7z / CBZ / CBR / CB7）
3. 必要なランタイム（VC++ CRT / DirectML / ONNX Runtime / 7z.dll / pdfium.dll / 初期 ONNX モデル）はすべて同梱されているため、追加導入は不要です。

### ポータブル版
1. [KomaView-Portable-x64.zip](https://github.com/pfutoz/KomaView/releases/latest/download/KomaView-Portable-x64.zip) を任意のフォルダに展開し、`KomaView.exe` を起動します。
2. 設定と閲覧履歴は `%LOCALAPPDATA%\KomaView\` に保存されます。

### 自動アップデート (v1.3.0〜)
- 起動時にバックグラウンドで GitHub Releases の最新バージョンを自動確認します（設定または「ヘルプ」メニューから手動確認や自動確認の ON/OFF も可能）。
- 新バージョンが公開されると画面右上に通知バナーが表示され、「**今すぐ更新 (Inno Setup)**」をクリックすると `KomaView-Setup-x64.exe` をダウンロードしてサイレント更新＆自動再起動を行います。
- 現在のバージョンはタイトルバー・メニューバー右端・「ヘルプ」メニュー・設定パネルで確認できます。

## 主な特徴

- **圧倒的な安定性（プロセス分離 + ログ/ダンプ）**:
  - 書庫展開（`7z.dll`）と画像デコード（WIC + `stb_image` + PDFium）を隔離ワーカープロセス `KomaWorker.exe` に分離。破損書庫・破損画像でワーカーがクラッシュしても本体は落ちず自動復旧します。
  - ログ出力の ON/OFF 切替、および未処理例外時の `.dmp` クラッシュダンプ自動生成に対応。
- **多段圧縮アーカイブ & PDF & 自然順連続閲覧**:
  - ZIP / RAR4 / RAR5 / 7z / TAR / CBZ / CBR / CB7 を最大 8 段までインメモリで再帰展開。PDF の直接閲覧にも対応。
  - Windows `StrCmpLogicalW` による自然順ソート、ファイル別の閲覧位置記憶、末尾到達時の次フォルダ/書庫への自動移動に対応。
- **DirectML AI 超解像（RTX 5070 フル活用 & 内蔵 GPU 自動適応）**:
  - ONNX Runtime + DirectML により NVIDIA / AMD / Intel GPU を単一バイナリでサポート。
  - GPU と VRAM 容量に応じた自動プロファイリング（ハイエンド GPU 向け大タイル＆複数ページ先読み / ノートPC向け省 VRAM モード）および UI からの GPU・モデル切替に対応。
- **古いスキャン漫画向けリアルタイム画質補正（DX12 シェーダー）**:
  - 紙の黄ばみ除去、黒/白レベル補正、ガンマ、モノクロノイズ除去、シャープネス、Before/After 比較スライダー。
- **快適な閲覧 UI**:
  - 見開き表示（右綴じ/左綴じ・表紙単独・1ページずらし・横長自動単独表示）、ルーペ拡大鏡、配置選択可能なベクターアイコンツールバー、ミニマルページ/ファイル名常時オーバーレイ、**画面左端のキーバインド一覧オーバーレイ (`K` / `F1` / `?`)**、ウィンドウ位置記憶、起動スプラッシュ。

## 主なショートカットキー

アプリ内で **`K`** / **`F1`** / **`?`** を押すと、画面左端に最新のキーバインド一覧をオーバーレイ表示できます（`Esc` で閉じる）。

| カテゴリ | キー | 機能 |
|---|---|---|
| ページ移動 | `←` / `A`, `→` / `D` | 次 / 前のページ（右綴じ/左綴じ連動） |
| ページ移動 | `Space` / `PageDown`, `Backspace` / `PageUp` | 次 / 前のページ |
| ページ移動 | `Home` / `End` | 先頭 / 末尾ページ |
| 書庫・フォルダ | `O` / `Ctrl+O` | 書庫・PDF・画像を開く / フォルダを開く |
| 書庫・フォルダ | `]` / `[` (または `Ctrl+PgDn` / `Ctrl+PgUp`) | 次 / 前のフォルダ・書庫へ移動 |
| 表示・ズーム | `M` / `Shift+←・→` | 見開き表示 ON/OFF / 見開き 1 ページずらし |
| 表示・ズーム | `1` / `2` / `3` / `4` | ウィンドウ / 幅 / 高さ / 原寸フィット |
| 表示・ズーム | `+` / `-` / `0` / `Ctrl+ホイール` | 拡大 / 縮小 / ズームリセット |
| 表示・ズーム | `L` / 右ドラッグ | ルーペ拡大鏡 |
| AI・UI | `U` / `C` / `S` | AI超解像 ON/OFF / 比較バー / 設定パネル |
| AI・UI | `Tab` / `B` / `I` / `H` | サイドバー / サムネイルバー / ページ情報 / HUD |
| AI・UI | `K` / `F1` / `?` | キーバインド一覧オーバーレイ（画面左端） |
| ウィンドウ | `F11` / `Esc` | フルスクリーン切替 / 解除 |

## ビルド方法

### 前提環境
- Windows 10 / 11 (x64)
- Visual Studio 2022 / 2026（C++ デスクトップ開発ワークロード）
- CMake 3.24+ / Ninja
- Inno Setup 6（インストーラ生成時：`winget install JRSoftware.InnoSetup`）

### 1. 外部依存の取得（ONNX Runtime DirectML / 7z.dll / PDFium / 初期 ONNX モデル）
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\setup_deps.ps1
```

### 2. ビルド & テスト
Visual Studio の x64 Developer Command Prompt（または `vcvars64.bat` 読み込み後）で実行：
```cmd
cmake --preset x64-release
cmake --build --preset x64-release
ctest --preset x64-release --output-on-failure
```

### 3. ポータブル ZIP & Windows インストーラ生成
```powershell
powershell -ExecutionPolicy Bypass -File .\scripts\build_installer.ps1
```
`dist/KomaView-Portable-x64.zip` および `dist/KomaView-Setup-x64.exe`（Inno Setup 6 導入時）が生成されます。
