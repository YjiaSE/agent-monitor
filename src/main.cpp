#include "app.hpp"
#include "codex_api.hpp"
#include "monitor.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <optional>
#include <string>

namespace {

void print_usage(const char* argv0) {
    std::cout
        << "agnet-monitor (C++20 TUI · Codex / Gemini CLI / Antigravity)\n"
        << "实时监测 Codex、Gemini CLI 与 Antigravity 多账号剩余用量，并支持分平台一键切换。\n\n"
        << "用法:\n"
        << "  " << argv0 << " [选项]\n\n"
        << "选项:\n"
        << "  --demo                        启动演示模式 (模拟 Codex/Gemini/Antigravity 账号，不修改本地配置)\n"
        << "  --provider <all|codex|gemini|antigravity>\n"
        << "                                指定平台过滤 (用于 TUI 初始视图、--status、--switch-best、--import)\n"
        << "  --interval <秒>               自动轮询刷新间隔，默认 60 秒 (最小 10)\n"
        << "  --codex-home <目录>           指定 CODEX_HOME 目录 (默认 $CODEX_HOME 或 ~/.codex)\n"
        << "  --gemini-home <目录>          指定 GEMINI_HOME 目录 (默认 $GEMINI_HOME 或 ~/.gemini)\n"
        << "  --antigravity-auth <文件路径> 指定 Antigravity 凭证文件 (默认 ~/.gemini/antigravity-cli/oauth_creds.json)\n"
        << "  --status                      非交互模式：拉取并打印所有账号当前余量表\n"
        << "  --switch <序号|备注|邮箱|ID>  非交互模式：一键切换指定账号\n"
        << "  --switch-best                 非交互模式：自动切换至余量最高的可用账号\n"
        << "  --import <凭证JSON路径>       从指定文件导入账号到账号库 (配合 --provider 指定平台)\n"
        << "  --alias <备注名>              配合 --import 使用，设置账号备注\n"
        << "  -h, --help                    显示此帮助信息\n";
}

std::string pad_display(std::string_view s, int width) {
    std::string t = codex::tui::truncate_display(s, width);
    int w = codex::tui::display_width(t);
    if (w < width) t.append(static_cast<size_t>(width - w), ' ');
    return t;
}

int run_cli_status(codex::QuotaMonitor& monitor, std::optional<codex::Provider> filter) {
    monitor.refresh_all_sync(filter);
    auto all = monitor.snapshot_accounts();
    std::vector<codex::MonitoredAccount> list;
    for (const auto& ma : all) {
        if (!filter || ma.record.provider == *filter) list.push_back(ma);
    }

    if (list.empty()) {
        std::cout << "账号库为空。请运行 cw 按 [a] 添加账号，或使用 --import <凭证文件> --provider <codex|gemini|antigravity>。\n";
        return 0;
    }

    std::cout << pad_display("#", 4) << pad_display(" ", 3) << pad_display("平台", 6)
              << pad_display("账号备注", 22) << pad_display("套餐", 7)
              << pad_display("主配额", 9) << pad_display("次配额", 9) << "状态\n";
    std::cout << std::string(84, '-') << "\n";
    for (size_t i = 0; i < list.size(); ++i) {
        const auto& ma = list[i];
        std::string plan = !ma.usage.plan_type.empty() ? ma.usage.plan_type : ma.record.plan_type;
        if (plan.empty()) plan = "--";

        auto fmt_pct = [](double v) -> std::string {
            if (v < 0.0) return "--";
            return std::to_string(static_cast<int>(std::round(v))) + "%";
        };

        std::string status = "正常";
        if (ma.fetch_state == codex::FetchState::ApiKeyMode) status = "API Key";
        else if (ma.fetch_state == codex::FetchState::AuthExpired) status = "需重新登录 (" + ma.last_error + ")";
        else if (ma.fetch_state == codex::FetchState::Error) status = "异常 (" + ma.last_error + ")";
        else if (ma.usage.limit_reached || !ma.usage.allowed) status = "已限流";

        std::cout << pad_display(std::to_string(i + 1), 4)
                  << pad_display(ma.record.is_active ? "★" : " ", 3)
                  << pad_display(codex::provider_short_tag(ma.record.provider), 6)
                  << pad_display(ma.record.alias, 22)
                  << pad_display(plan, 7)
                  << pad_display(fmt_pct(ma.primary_remaining()), 9)
                  << pad_display(fmt_pct(ma.secondary_remaining()), 9)
                  << status << "\n";
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    bool demo_mode = false;
    bool cli_status = false;
    bool cli_switch_best = false;
    std::optional<int> interval_override;
    codex::StorePaths paths;
    std::optional<codex::Provider> provider_filter;
    std::string switch_target;
    std::string import_path;
    std::string import_alias;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--demo") {
            demo_mode = true;
        } else if (arg == "--status") {
            cli_status = true;
        } else if (arg == "--switch-best") {
            cli_switch_best = true;
        } else if (arg == "--interval" && i + 1 < argc) {
            interval_override = std::max(10, std::atoi(argv[++i]));
        } else if (arg == "--provider" && i + 1 < argc) {
            std::string pv = argv[++i];
            if (pv == "all" || pv == "ALL") {
                provider_filter.reset();
            } else if (auto p = codex::provider_from_string(pv)) {
                provider_filter = *p;
            } else {
                std::cerr << "未知平台: " << pv << " (可选: all, codex, gemini, antigravity)\n";
                return 2;
            }
        } else if (arg == "--codex-home" && i + 1 < argc) {
            paths.codex_home = argv[++i];
        } else if (arg == "--gemini-home" && i + 1 < argc) {
            paths.gemini_home = argv[++i];
        } else if (arg == "--antigravity-auth" && i + 1 < argc) {
            paths.antigravity_auth_file = argv[++i];
        } else if (arg == "--switch" && i + 1 < argc) {
            switch_target = argv[++i];
        } else if (arg == "--import" && i + 1 < argc) {
            import_path = argv[++i];
        } else if (arg == "--alias" && i + 1 < argc) {
            import_alias = argv[++i];
        } else {
            std::cerr << "未知参数: " << arg << "\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    codex::CodexApi::global_init();

    int rc = 0;
    {
        codex::QuotaMonitor monitor(paths, demo_mode);
        std::string init_err;
        if (!monitor.init(&init_err)) {
            std::cerr << "初始化失败: " << init_err << "\n";
            codex::CodexApi::global_cleanup();
            return 1;
        }

        if (!import_path.empty()) {
            codex::Provider target_prov = provider_filter.value_or(codex::Provider::Codex);
            std::string msg;
            auto id = monitor.import_from_file(import_path, target_prov, import_alias, &msg);
            std::cout << msg << "\n";
            rc = id ? 0 : 1;
        } else if (!switch_target.empty()) {
            auto all = monitor.snapshot_accounts();
            std::vector<codex::MonitoredAccount> list;
            for (const auto& ma : all) {
                if (!provider_filter || ma.record.provider == *provider_filter) list.push_back(ma);
            }
            std::string target_id;
            char* endp = nullptr;
            long idx = std::strtol(switch_target.c_str(), &endp, 10);
            if (endp && *endp == '\0' && idx >= 1 && static_cast<size_t>(idx) <= list.size()) {
                target_id = list[static_cast<size_t>(idx - 1)].record.id;
            } else {
                for (const auto& ma : list) {
                    if (ma.record.id == switch_target || ma.record.alias == switch_target ||
                        ma.record.email == switch_target) {
                        target_id = ma.record.id;
                        break;
                    }
                }
            }
            if (target_id.empty()) {
                std::cerr << "未找到匹配账号: " << switch_target << "\n";
                rc = 1;
            } else {
                std::string msg;
                bool ok = monitor.switch_to_account(target_id, &msg);
                std::cout << msg << "\n";
                rc = ok ? 0 : 1;
            }
        } else if (cli_switch_best) {
            monitor.refresh_all_sync(provider_filter);
            std::string msg;
            auto best = monitor.switch_to_best_account(provider_filter, &msg);
            std::cout << msg << "\n";
            rc = best ? 0 : 1;
        } else if (cli_status) {
            rc = run_cli_status(monitor, provider_filter);
        } else {
            codex::MonitorApp app(monitor, interval_override, provider_filter);
            rc = app.run();
        }
    }

    codex::CodexApi::global_cleanup();
    return rc;
}
