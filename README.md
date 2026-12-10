# KomaView

Windows 向けの超高速・高安定・多段アーカイブ対応・PDF対応・DirectML AI 超解像 漫画/画像ビューワー（C++20 + DirectX 12 + Dear ImGui）。

## ダウンロード (最新版 v1.2.1)

- **Windows インストーラ**: [KomaView-Setup-x64.exe](https://github.com/pfutoz/KomaView/releases/download/v1.2.1/KomaView-Setup-x64.exe)
- **ポータブル版 (解凍して即起動)**: [KomaView-Portable-x64.zip](https://github.com/pfutoz/KomaView/releases/download/v1.2.1/KomaView-Portable-x64.zip)
- **リリース一覧**: https://github.com/pfutoz/KomaView/releases/latest

## 主な特徴

- **圧倒的な安定性（プロセス分離 + ログ/ダンプ）**:
  - 書庫展開（`7z.dll`）と画像デコード（WIC + `stb_image`）を隔離ワーカープロセス `KomaWorker.exe` に分離。破損書庫・破損画像でワーカーがクラッシュしても本体は落ちず自動復旧します。
  - 常時フラッシュログ（`logs/KomaView.log` / `logs/KomaWorker.log`）および未処理例外時の `.dmp` クラッシュダンプ自動生成に対応。
- **多段圧縮アーカイブ & 自然順連続閲覧**:
  - ZIP / RAR4 / RAR5 / 7z / TAR / CBZ / CBR / CB7 等を最大 8 段までインメモリで再帰展開。
  - Windows `StrCmpLogicalW` による自然順ソートで、フォルダと多段アーカイブの境界をまたいでシームレスに閲覧可能。
- **DirectML AI 超解像（RTX 5070 フル活用 & 内蔵 GPU 自動適応）**:
  - ONNX Runtime + DirectML により NVIDIA / AMD / Intel GPU を単一バイナリでサポート。
  - GPU と VRAM 容量に応じた自動プロファイリング（ハイエンド GPU 向け大タイル＆複数ページ先読み / ノートPC向け省 VRAM モード）および UI からの GPU・モデル切替に対応。
- **古いスキャン漫画向けリアルタイム画質補正（DX12 シェーダー）**:
  - 紙の黄ばみ除去、黒/白レベル補正、ガンマ、モノクロノイズ除去、シャープネス、Before/After 比較スライダー。
- **快適な閲覧 UI**:
  - 見開き表示（右綴じ/左綴じ・表紙単独・1ページずらし・横長自動単独表示）、ルーペ拡大鏡、配置選択可能なベクターアイコンツールバー、ミニマルページ/ファイル名常時オーバーレイ、ウィンドウ位置記憶、シネマティック起動スプラッシュ。

## ビルド方法

### 前提環境
- Windows 10 / 11 (x64)
- Visual Studio 2022 / 2026（C++ デスクトップ開発ワークロード）
- CMake 3.24+ / Ninja

### 1. 外部依存の取得（ONNX Runtime DirectML / 7z.dll / 初期 ONNX モデル）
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
