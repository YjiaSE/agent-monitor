# agnet-monitor (C++20 TUI · Codex / Gemini / Antigravity)
<<<<<<< HEAD

一款使用纯 C++20 编写的终端交互界面（TUI）工具，用于统一实时监测 **OpenAI Codex**、**Google Gemini CLI** 与 **Google Antigravity** 三个平台的多账号剩余用量，支持多账号安全托管、浏览器 OAuth 登录添加，以及分平台一键切换生效账号。
=======
>>>>>>> 5407d71 (add other ai usage info)

一款使用纯 C++20 编写的终端交互界面（TUI）工具，用于统一实时监测 **OpenAI Codex**、**Google Gemini CLI** 与 **Google Antigravity** 三个平台的多账号剩余用量，支持多账号安全托管、浏览器 OAuth 登录添加，以及分平台一键切换生效账号。
![example](./imgs/info.png)
## 核心特性

- **三平台统一监控（顶部 `Tab` 键或鼠标点击切换视图）**：
  - **OpenAI Codex** (`CDX`)：查询 `chatgpt.com/backend-api/wham/usage`，展示 5 小时主窗口、7 天每周窗口、Code Review 限额、专项模型（如 Codex Spark）与 Credits；自动识别并原子切换 `~/.codex/auth.json`。
  - **Google Gemini CLI** (`GEM`)：查询 `cloudcode-pa.googleapis.com/v1internal:loadCodeAssist` 与 `v1internal:retrieveUserQuota`，展示 Pro/Flash 配额与各子模型（`gemini-2.5-pro` / `flash` / `flash-lite` 等）剩余比例与重置倒计时；自动识别并原子切换 `~/.gemini/oauth_creds.json` 与 `~/.gemini/google_accounts.json`。
  - **Google Antigravity** (`AGY`)：查询 `cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary` 与 `v1internal:fetchAvailableModels`，展示 Gemini 5h/周限额、Claude/GPT 分组限额以及各模型（如 Gemini 4 Neon / Carbon / Hydrogen 等）独立余量；支持导入与切换 Antigravity 凭证文件（默认 `~/.gemini/antigravity-cli/oauth_creds.json` 或 `$ANTIGRAVITY_AUTH_FILE`）。
- **多种方式添加账号（`a` 键先选平台，再选添加方式）**：
  1. **浏览器 OAuth PKCE 登录**：内置本地回环服务（Codex `localhost:1455`，Gemini/Antigravity `localhost:1456`），亦支持远程 SSH 手动粘贴回调 URL。
  2. **导入当前激活凭证**：一键收录对应平台当前生效的凭证文件。
  3. **从本地 JSON 凭证文件导入**：支持导入任意备份文件（Antigravity 亦支持直接导入兼容的 Google OAuth 凭证文件）。
  4. **手动粘贴 JSON 或 Token**：支持 Bracketed Paste 直接粘贴大段凭证 JSON 或 `access_token` / `refresh_token`。
- **分平台一键切换账号**：
  - `Enter` / `s` / 双击行：立即切换选中账号所属平台的生效凭证文件（自动同步旧号刷新后的 Token、保留首次与最近备份、`0600` 权限原子写入，三平台相互独立互不干扰）。
  - 数字键 `1`~`9`：一键直达切换当前视图第 1~9 号账号。
  - `b` 键：自动挑选并切换至当前平台余量最高的可用账号。
- **自动 OAuth Token 续期**：Token 临期或返回 `401` 时自动通过 `refresh_token` 续期并写回账号库与当前生效凭证文件（Google OAuth 如需 client_secret，可通过 `GEMINI_OAUTH_CLIENT_SECRET` / `ANTIGRAVITY_OAUTH_CLIENT_SECRET` 环境变量或凭证 JSON 中的 `client_secret` 提供）。

## 编译构建

需要 C++20 编译器（Clang / GCC）、CMake ≥ 3.16 与系统 `libcurl`：

```bash
cd codex-monitor
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## 使用方法

```bash
# 启动交互式 TUI（自动发现并同步 ~/.codex/auth.json、~/.gemini/oauth_creds.json 与 Antigravity 凭证）
./build/cw

# 演示模式（展示 Codex + Gemini + Antigravity 共 8 个模拟账号，不修改本地配置）
./build/cw --demo

# 启动时直接定位到指定平台视图
./build/cw --provider gemini
./build/cw --provider antigravity

# 非交互 CLI 模式：打印全平台或指定平台所有账号余量
./build/cw --status
./build/cw --status --provider antigravity

# 非交互 CLI 模式：一键切换或切至最高余量账号
./build/cw --switch "Gemini 个人 Pro"
./build/cw --switch-best --provider codex

# 从文件导入指定平台账号
./build/cw --import ~/backup/gemini_work.json --provider gemini --alias "公司 Gemini"
./build/cw --import ~/backup/agy_ultra.json --provider antigravity --alias "AGY Ultra"
```

## 快捷键一览

| 快捷键 | 功能 |
| --- | --- |
| `↑` / `↓` 或 `j` / `k` | 在分组行与账号行间上下移动（支持鼠标点击与滚轮） |
| `Enter` / 点击分组行 | 分组行：折叠或展开该 Agent 分组；账号行：一键切换生效账号 |
| `Space` / `←` / `→` | 折叠或展开当前所属 Agent 分组 |
| `c`（或 `z`） | 一键全部折叠 / 全部展开所有 Agent 分组 |
| `Tab` / `Shift+Tab` / `[` `]` | 切换顶部平台视图（全部 / Codex / Gemini / Antigravity） |
| `1` ~ `9` | 一键直达切换当前已展开列表的第 1~9 号账号 |
| `b` | 自动切换至当前 Agent 分组内余量最高的可用账号 |
| `a` | 添加新账号（在分组行按 `a` 直接添加该 Agent 账号） |
| `e` / `d` | 修改账号备注名 / 从列表移除账号 |
| `r` / `R` / `t` | 刷新当前账号或分组 / 并发刷新全部平台账号 / 强制刷新 OAuth Token |
| `p` / `+` / `-` | 暂停或恢复自动轮询 / 调整轮询间隔（±15s） |
| `o` | 切换组内排序方式（默认 / 激活优先 / 主余量↓ / 次余量↓） |
| `?` / `q` | 显示帮助弹窗 / 安全退出 |
