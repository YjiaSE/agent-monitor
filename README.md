# Codex Quota Monitor (C++20 TUI)

一款使用纯 C++20 编写的终端交互界面（TUI）工具，用于实时监测多个 OpenAI Codex 账号的剩余用量（5 小时窗口、每周窗口、Code Review 及专项模型限额），支持多账号管理、浏览器 OAuth 登录添加，以及一键切换生效账号（原子更新 `~/.codex/auth.json`）。

## 核心特性

- **实时多账号余量监控**：并发查询 `https://chatgpt.com/backend-api/wham/usage`，展示每个账号的 **5h 剩余用量**、**7d 每周剩余用量**、重置倒计时与本地重置时间、套餐类型（`PRO` / `PLUS` / `TEAM` / `FREE` / `API`）以及专项限额（如 Code Review / Codex Spark）。
- **多种方式添加账号（`a` 键）**：
  1. **浏览器 OAuth 登录**：内置 PKCE + `localhost:1455` 回调服务，自动拉起浏览器授权并将新账号独立保存到账号库（不覆盖当前激活号），亦支持远程 SSH 场景手动粘贴回调 URL。
  2. **导入当前激活账号**：一键收录当前 `~/.codex/auth.json`。
  3. **从文件导入**：导入任意路径下的 `auth.json`。
  4. **手动粘贴导入**：直接粘贴完整 `auth.json` 或 `access_token` / `refresh_token`。
- **一键切换账号**：
  - 按 `Enter` / `s` / 双击行：立即切换选中账号到 `~/.codex/auth.json`（自动同步旧号刷新后的 Token、保留首次与最近备份、`0600` 权限原子写入）。
  - 按数字键 `1`~`9`：一键直达切换前 9 个账号。
  - 按 `b`：自动挑选并切换至当前余量最高的可用账号。
- **自动 OAuth Token 续期**：检测到 Token 临期或返回 `401` 时自动通过 `refresh_token` 续期并写回账号库（当前激活号同步写回 `~/.codex/auth.json`）。
- **零外部 TUI 依赖**：仅依赖系统 `libcurl` 与 C++20 标准库，原生双缓冲 TrueColor 渲染，完美对齐中文/CJK 宽字符，支持鼠标点击、滚轮和 Bracketed Paste 粘贴。

## 编译构建

需要 C++20 编译器（Clang / GCC）、CMake ≥ 3.16 与 `libcurl`（macOS SDK 自带）：

```bash
cd codex-monitor
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

编译完成后可执行文件位于 `./build/codex-monitor`。

## 使用方法

```bash
# 启动交互式 TUI（自动识别并导入当前 ~/.codex/auth.json）
./build/codex-monitor

# 演示模式（使用内置模拟多账号预览 UI，不会修改本地任何配置）
./build/codex-monitor --demo

# 自定义自动刷新间隔（默认 60 秒）
./build/codex-monitor --interval 30

# 非交互 CLI 模式：直接打印所有账号余量表
./build/codex-monitor --status

# 非交互 CLI 模式：按序号/备注名/邮箱一键切换账号
./build/codex-monitor --switch 2
./build/codex-monitor --switch "主号 Pro"

# 非交互 CLI 模式：自动切换至余量最高的可用账号
./build/codex-monitor --switch-best

# 从文件导入账号
./build/codex-monitor --import ~/backup/work-auth.json --alias "公司号"
```

## 快捷键一览

| 快捷键 | 功能 |
| --- | --- |
| `↑` / `↓` 或 `j` / `k` | 上下选择账号（亦支持鼠标点击与滚轮） |
| `Enter` / `s` / 双击 | 一键切换选中账号到 `~/.codex/auth.json` |
| `1` ~ `9` | 一键直达切换对应序号账号 |
| `b` | 自动切换至当前余量最高的可用账号 |
| `a` | 添加新账号（OAuth 登录 / 导入文件 / 手动粘贴） |
| `e` / `d` | 修改账号备注名 / 从列表移除账号 |
| `r` / `R` | 刷新选中账号 / 并发刷新全部账号余量 |
| `t` | 强制刷新选中账号的 OAuth Token |
| `p` / `+` / `-` | 暂停或恢复自动轮询 / 调整刷新周期（±15s） |
| `o` | 切换排序方式（默认 / 激活优先 / 5h余量↓ / 周余量↓） |
| `?` / `q` | 显示帮助弹窗 / 安全退出 |

## 数据存储说明

- **当前生效凭证**：`$CODEX_HOME/auth.json`（默认 `~/.codex/auth.json`）
- **多账号库目录**：`$CODEX_HOME/monitor_accounts/`（权限 `0700`，内部凭证文件权限 `0600`）
- 首次切换前会自动在 `monitor_accounts/initial_backup.auth.json` 保存原始凭证备份。
