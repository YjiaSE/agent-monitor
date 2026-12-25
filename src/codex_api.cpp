#include "codex_api.hpp"
#include "crypto.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <curl/curl.h>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <poll.h>
#include <regex>
#include <signal.h>
#include <sstream>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>

namespace codex {

namespace {

std::atomic<bool> g_abort_io{false};

int curl_xfer_cb(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return g_abort_io.load() ? 1 : 0;
}

size_t curl_write_cb(char* ptr, size_t size, size_t nmemb, void* userdata) {
    auto* out = static_cast<std::string*>(userdata);
    out->append(ptr, size * nmemb);
    return size * nmemb;
}

struct HttpResult {
    bool ok = false;
    long status = 0;
    std::string body;
    std::string error;
};

HttpResult http_request(const std::string& url,
                        bool is_post,
                        const std::vector<std::string>& headers,
                        const std::string& post_body,
                        const char* user_agent = "codex_cli_rs/0.0.0 (Mac OS; arm64)") {
    HttpResult res;
    if (g_abort_io.load()) {
        res.error = "已取消";
        return res;
    }
    CURL* curl = curl_easy_init();
    if (!curl) {
        res.error = "libcurl 初始化失败";
        return res;
    }

    struct curl_slist* header_list = nullptr;
    for (const auto& h : headers) {
        header_list = curl_slist_append(header_list, h.c_str());
    }

    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, header_list);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &res.body);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, curl_xfer_cb);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent);

    if (is_post) {
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(post_body.size()));
    }

    CURLcode code = curl_easy_perform(curl);
    if (code != CURLE_OK) {
        res.error = std::string("网络错误: ") + curl_easy_strerror(code);
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &res.status);
        res.ok = true;
    }

    if (header_list) curl_slist_free_all(header_list);
    curl_easy_cleanup(curl);
    return res;
}

std::string find_executable(const std::string& name, const std::vector<std::string>& extra_paths) {
    for (const auto& p : extra_paths) {
        if (!p.empty() && ::access(p.c_str(), X_OK) == 0) return p;
    }
    if (const char* path_env = std::getenv("PATH")) {
        std::string_view pv(path_env);
        size_t pos = 0;
        while (pos < pv.size()) {
            size_t colon = pv.find(':', pos);
            if (colon == std::string_view::npos) colon = pv.size();
            if (colon > pos) {
                std::string cand = std::string(pv.substr(pos, colon - pos)) + "/" + name;
                if (::access(cand.c_str(), X_OK) == 0) return cand;
            }
            pos = colon + 1;
        }
    }
    return {};
}

struct SubprocessResult {
    bool ran = false;
    bool timed_out = false;
    int exit_code = -1;
    std::string stdout_str;
};

SubprocessResult run_subprocess_capture(const std::string& binary_path,
                                        const std::vector<std::string>& args,
                                        int timeout_ms) {
    SubprocessResult res;
    if (binary_path.empty() || g_abort_io.load()) return res;

    int pipefd[2];
    if (::pipe(pipefd) != 0) return res;

    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return res;
    }

    if (pid == 0) {
        ::setpgid(0, 0);
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[1]);

        int devnull = ::open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            ::dup2(devnull, STDIN_FILENO);
            ::dup2(devnull, STDERR_FILENO);
            if (devnull > 2) ::close(devnull);
        }

        std::vector<char*> argv;
        argv.reserve(args.size() + 2);
        argv.push_back(const_cast<char*>(binary_path.c_str()));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);

        ::execv(binary_path.c_str(), argv.data());
        ::_exit(127);
    }

    ::close(pipefd[1]);
    res.ran = true;

    int flags = ::fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) ::fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    char buf[4096];
    bool eof = false;

    while (!eof) {
        if (g_abort_io.load()) {
            ::kill(-pid, SIGKILL);
            ::kill(pid, SIGKILL);
            break;
        }
        auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            res.timed_out = true;
            ::kill(-pid, SIGKILL);
            ::kill(pid, SIGKILL);
            break;
        }
        int rem_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        pollfd pfd{pipefd[0], POLLIN, 0};
        int rc = ::poll(&pfd, 1, std::min(100, std::max(1, rem_ms)));
        if (rc > 0 && (pfd.revents & (POLLIN | POLLHUP))) {
            while (true) {
                ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
                if (n > 0) {
                    res.stdout_str.append(buf, static_cast<size_t>(n));
                    if (res.stdout_str.size() > 2 * 1024 * 1024) {
                        eof = true;
                        break;
                    }
                } else if (n == 0) {
                    eof = true;
                    break;
                } else {
                    break;
                }
            }
        }
    }

    ::close(pipefd[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (WIFEXITED(status)) {
        res.exit_code = WEXITSTATUS(status);
    }
    return res;
}

std::string lower_str(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

RateWindow parse_window(const Json* obj, int64_t fetched_at) {
    RateWindow w;
    if (!obj || !obj->is_object()) return w;
    w.present = true;
    if (auto v = obj->get_double("used_percent")) {
        w.used_percent = std::clamp(*v, 0.0, 100.0);
    }
    if (auto v = obj->get_int("limit_window_seconds")) {
        w.limit_window_seconds = *v;
    }
    if (auto v = obj->get_int("reset_after_seconds")) {
        w.reset_after_seconds = *v;
    }
    if (auto v = obj->get_int("reset_at")) {
        w.reset_at = *v;
    } else if (w.reset_after_seconds > 0 && fetched_at > 0) {
        w.reset_at = fetched_at + w.reset_after_seconds;
    }
    return w;
}

std::string trim_trailing_slash(std::string s) {
    while (!s.empty() && s.back() == '/') s.pop_back();
    return s;
}

std::string extract_error_detail(const std::string& body, long status) {
    if (auto j = Json::parse(body)) {
        if (j->is_object()) {
            if (auto msg = j->get_string("error_description")) return *msg;
            if (auto msg = j->get_string("detail")) return *msg;
            if (const Json* err = j->find("error")) {
                if (err->is_string()) return err->as_string();
                if (err->is_object()) {
                    if (auto m = err->get_string("message")) return *m;
                    if (auto c = err->get_string("status")) return *c;
                    if (auto c2 = err->get_string("code")) return *c2;
                }
            }
        }
    }
    return "HTTP " + std::to_string(status);
}

TokenResponse parse_token_http_response(const HttpResult& http) {
    TokenResponse resp;
    resp.http_status = http.status;
    if (!http.ok) {
        resp.error = http.error;
        return resp;
    }
    if (http.status < 200 || http.status >= 300) {
        resp.error = extract_error_detail(http.body, http.status);
        return resp;
    }
    std::string parse_err;
    auto j = Json::parse(http.body, &parse_err);
    if (!j || !j->is_object()) {
        resp.error = "OAuth 响应解析失败: " + parse_err;
        return resp;
    }
    resp.access_token = j->get_string("access_token").value_or("");
    resp.refresh_token = j->get_string("refresh_token").value_or("");
    resp.id_token = j->get_string("id_token").value_or("");
    resp.expires_in = j->get_int("expires_in").value_or(0);
    resp.scope = j->get_string("scope").value_or("");
    if (resp.access_token.empty()) {
        resp.error = "OAuth 响应缺少 access_token";
        return resp;
    }
    resp.ok = true;
    return resp;
}

std::string normalize_google_tier(const std::string& raw) {
    std::string lo = lower_str(raw);
    if (lo.empty()) return "";
    if (lo.find("ultra") != std::string::npos) return "ultra";
    if (lo.find("enterprise") != std::string::npos) return "enterprise";
    if (lo.find("team") != std::string::npos) return "team";
    if (lo.find("pro") != std::string::npos) return "pro";
    if (lo.find("plus") != std::string::npos) return "plus";
    if (lo.find("standard") != std::string::npos) return "std";
    if (lo.find("free") != std::string::npos || lo.find("legacy") != std::string::npos) return "free";
    return raw;
}

// Attempt to read optional client_id/client_secret from local oauth_clients.json or installed gemini-cli oauth2.js
void try_resolve_google_oauth_client(Provider provider, std::string& client_id, std::string& client_secret) {
    // 1. Check ~/.codex/monitor_accounts/oauth_clients.json
    if (client_secret.empty()) {
        auto cfg_path = AccountStore::default_codex_home() / "monitor_accounts" / "oauth_clients.json";
        std::ifstream ifs(cfg_path);
        if (ifs.is_open()) {
            std::ostringstream oss;
            oss << ifs.rdbuf();
            if (auto j = Json::parse(oss.str()); j && j->is_object()) {
                if (const Json* sub = j->find(provider_to_string(provider)); sub && sub->is_object()) {
                    if (auto cid = sub->get_string("client_id"); cid && !cid->empty()) client_id = *cid;
                    if (auto cs = sub->get_string("client_secret"); cs && !cs->empty()) client_secret = *cs;
                }
            }
        }
    }

    // 2. For Gemini CLI, check if @google/gemini-cli is installed on disk and read its public oauth2.js constants
    if (provider == Provider::Gemini && client_secret.empty()) {
        std::vector<std::filesystem::path> candidates;
        std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";
        if (std::string gbin = find_executable("gemini", {"/opt/homebrew/bin/gemini", "/usr/local/bin/gemini",
                                                          home + "/.local/bin/gemini"});
            !gbin.empty()) {
            std::error_code ec;
            auto real = std::filesystem::canonical(gbin, ec);
            if (!ec) {
                auto pkg_root = real.parent_path().parent_path();
                candidates.push_back(pkg_root / "node_modules/@google/gemini-cli-core/dist/src/code_assist/oauth2.js");
                candidates.push_back(pkg_root / "../gemini-cli-core/dist/src/code_assist/oauth2.js");
            }
        }
        candidates.push_back("/opt/homebrew/lib/node_modules/@google/gemini-cli/node_modules/@google/gemini-cli-core/dist/src/code_assist/oauth2.js");
        candidates.push_back("/usr/local/lib/node_modules/@google/gemini-cli/node_modules/@google/gemini-cli-core/dist/src/code_assist/oauth2.js");
        if (!home.empty()) {
            candidates.push_back(std::filesystem::path(home) / ".npm-global/lib/node_modules/@google/gemini-cli/node_modules/@google/gemini-cli-core/dist/src/code_assist/oauth2.js");
            candidates.push_back(std::filesystem::path(home) / ".bun/install/global/node_modules/@google/gemini-cli-core/dist/src/code_assist/oauth2.js");
        }

        static const std::regex re_id(R"(OAUTH_CLIENT_ID\s*=\s*['"]([^'"]+)['"])");
        static const std::regex re_sec(R"(OAUTH_CLIENT_SECRET\s*=\s*['"]([^'"]+)['"])");

        for (const auto& cand : candidates) {
            std::error_code ec;
            if (!std::filesystem::exists(cand, ec)) continue;
            std::ifstream ifs(cand);
            if (!ifs.is_open()) continue;
            std::ostringstream oss;
            oss << ifs.rdbuf();
            std::string content = oss.str();
            std::smatch m;
            if (std::regex_search(content, m, re_id) && m.size() >= 2) {
                client_id = m[1].str();
            }
            if (std::regex_search(content, m, re_sec) && m.size() >= 2) {
                client_secret = m[1].str();
                break;
            }
        }
    }
}

struct CodeAssistInfo {
    std::string project_id;
    std::string plan_type;
    long http_status = 0;
    std::string error;
};

CodeAssistInfo call_load_code_assist(const std::string& access_token,
                                     const std::string& known_project,
                                     const std::string& ide_type,
                                     const char* user_agent) {
    CodeAssistInfo info;
    info.project_id = known_project;

    Json body = Json::object();
    if (!known_project.empty()) {
        body["cloudaicompanionProject"] = known_project;
    }
    Json meta = Json::object();
    meta["ideType"] = ide_type;
    meta["platform"] = "PLATFORM_UNSPECIFIED";
    meta["pluginType"] = "GEMINI";
    body["metadata"] = std::move(meta);

    std::vector<std::string> headers = {
        "Authorization: Bearer " + access_token,
        "Content-Type: application/json",
        "Accept: application/json",
    };

    auto http = http_request(
        "https://cloudcode-pa.googleapis.com/v1internal:loadCodeAssist",
        true, headers, body.dump(), user_agent);
    info.http_status = http.status;
    if (!http.ok) {
        info.error = http.error;
        return info;
    }
    if (http.status < 200 || http.status >= 300) {
        info.error = extract_error_detail(http.body, http.status);
        return info;
    }

    auto j = Json::parse(http.body);
    if (!j || !j->is_object()) return info;

    if (const Json* proj = j->find("cloudaicompanionProject")) {
        if (proj->is_string() && !proj->as_string().empty()) {
            info.project_id = proj->as_string();
        } else if (proj->is_object()) {
            if (auto id = proj->get_string("id"); id && !id->empty()) {
                info.project_id = *id;
            }
        }
    }

    auto read_tier = [&](const char* key) -> std::string {
        if (const Json* t = j->find(key); t && t->is_object()) {
            if (auto id = t->get_string("id"); id && !id->empty()) return normalize_google_tier(*id);
            if (auto nm = t->get_string("name"); nm && !nm->empty()) return normalize_google_tier(*nm);
        }
        return {};
    };
    info.plan_type = read_tier("paidTier");
    if (info.plan_type.empty()) info.plan_type = read_tier("currentTier");
    return info;
}

std::string fetch_google_email(const std::string& access_token) {
    std::vector<std::string> headers = {
        "Authorization: Bearer " + access_token,
        "Accept: application/json",
    };
    auto http = http_request("https://www.googleapis.com/oauth2/v2/userinfo", false, headers, "");
    if (!http.ok || http.status < 200 || http.status >= 300) return {};
    if (auto j = Json::parse(http.body); j && j->is_object()) {
        return j->get_string("email").value_or("");
    }
    return {};
}

RateWindow window_from_fraction(double rem_frac, int64_t reset_at, int64_t fetched_at,
                                int64_t window_sec, const std::string& label) {
    RateWindow w;
    w.present = true;
    w.label = label;
    double clamped = std::clamp(rem_frac, 0.0, 1.0);
    w.used_percent = (1.0 - clamped) * 100.0;
    w.limit_window_seconds = window_sec;
    w.reset_at = reset_at;
    if (reset_at > 0 && fetched_at > 0 && reset_at > fetched_at) {
        w.reset_after_seconds = reset_at - fetched_at;
    }
    return w;
}

RateWindow parse_codexbar_window(const Json* obj, int64_t fetched_at, const std::string& label) {
    RateWindow w;
    if (!obj || !obj->is_object()) return w;
    w.present = true;
    w.label = label;
    if (auto u = obj->get_double("usedPercent")) {
        w.used_percent = std::clamp(*u, 0.0, 100.0);
    }
    if (auto mins = obj->get_int("windowMinutes")) {
        w.limit_window_seconds = *mins * 60LL;
    }
    if (auto ra = obj->get_string("resetsAt")) {
        w.reset_at = parse_iso8601_utc(*ra);
    }
    if (w.reset_at > 0 && fetched_at > 0 && w.reset_at > fetched_at) {
        w.reset_after_seconds = w.reset_at - fetched_at;
    }
    return w;
}

void update_min_window(RateWindow& dst, const RateWindow& cand) {
    if (!cand.present) return;
    if (!dst.present || cand.remaining_percent() < dst.remaining_percent() ||
        (cand.remaining_percent() == dst.remaining_percent() && cand.reset_at > 0 &&
         (dst.reset_at == 0 || cand.reset_at < dst.reset_at))) {
        std::string keep_label = dst.label;
        dst = cand;
        if (!keep_label.empty()) dst.label = keep_label;
    }
}

} // namespace

void CodexApi::global_init() {
    g_abort_io.store(false);
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

void CodexApi::global_cleanup() {
    curl_global_cleanup();
}

void CodexApi::set_abort_flag(bool abort) {
    g_abort_io.store(abort);
}

UsageSnapshot CodexApi::parse_usage_json(const Json& j, int64_t fetched_at) {
    UsageSnapshot snap;
    snap.provider = Provider::Codex;
    snap.fetched_at = fetched_at;
    if (!j.is_object()) {
        snap.error = "响应不是有效的 JSON 对象";
        return snap;
    }

    snap.user_id = j.get_string("user_id").value_or("");
    snap.account_id = j.get_string("account_id").value_or("");
    snap.email = j.get_string("email").value_or("");
    snap.plan_type = j.get_string("plan_type").value_or("");

    if (const Json* rl = j.find("rate_limit"); rl && rl->is_object()) {
        snap.has_rate_limit = true;
        snap.allowed = rl->get_bool("allowed").value_or(true);
        snap.limit_reached = rl->get_bool("limit_reached").value_or(false);
        snap.primary_window = parse_window(rl->find("primary_window"), fetched_at);
        snap.secondary_window = parse_window(rl->find("secondary_window"), fetched_at);
    }

    if (const Json* cr = j.find("code_review_rate_limit"); cr && cr->is_object()) {
        snap.has_code_review = true;
        snap.code_review_primary = parse_window(cr->find("primary_window"), fetched_at);
        snap.code_review_secondary = parse_window(cr->find("secondary_window"), fetched_at);
    }

    if (const Json* extra = j.find("additional_rate_limits"); extra && extra->is_array()) {
        for (const auto& item : extra->as_array()) {
            if (!item.is_object()) continue;
            AdditionalLimit al;
            al.id = item.get_string("id")
                        .value_or(item.get_string("metered_feature")
                                      .value_or(item.get_string("limit_name").value_or("")));
            al.title = item.get_string("title")
                           .value_or(item.get_string("limit_name")
                                         .value_or(al.id.empty() ? "Extra" : al.id));

            const Json* rl_node = item.find("rate_limit");
            if (rl_node && rl_node->is_object()) {
                al.allowed = rl_node->get_bool("allowed").value_or(true);
                al.limit_reached = rl_node->get_bool("limit_reached").value_or(false);
                al.primary_window = parse_window(rl_node->find("primary_window"), fetched_at);
                al.secondary_window = parse_window(rl_node->find("secondary_window"), fetched_at);
            } else {
                al.allowed = item.get_bool("allowed").value_or(true);
                al.limit_reached = item.get_bool("limit_reached").value_or(false);
                al.primary_window = parse_window(item.find("primary_window"), fetched_at);
                al.secondary_window = parse_window(item.find("secondary_window"), fetched_at);
            }
            if (al.primary_window.present || al.secondary_window.present) {
                snap.additional_limits.push_back(std::move(al));
            }
        }
    }

    if (const Json* crd = j.find("credits"); crd && crd->is_object()) {
        snap.credits.present = true;
        snap.credits.has_credits = crd->get_bool("has_credits").value_or(false);
        snap.credits.unlimited = crd->get_bool("unlimited").value_or(false);
        snap.credits.overage_limit_reached = crd->get_bool("overage_limit_reached").value_or(false);
        if (const Json* bal = crd->find("balance")) {
            if (bal->is_string()) snap.credits.balance = bal->as_string();
            else if (bal->is_number()) snap.credits.balance = bal->dump();
        }
    }

    snap.valid = true;
    return snap;
}

UsageSnapshot CodexApi::parse_gemini_quota_json(const Json& j, int64_t fetched_at) {
    UsageSnapshot snap;
    snap.provider = Provider::Gemini;
    snap.fetched_at = fetched_at;
    if (!j.is_object()) {
        snap.error = "Gemini 配额响应不是有效的 JSON 对象";
        return snap;
    }

    const Json* root = &j;
    if (const Json* resp = j.find("response"); resp && resp->is_object()) {
        root = resp;
    }

    struct BucketRec {
        std::string model_id;
        std::string display_name;
        double remaining_frac = 1.0;
        int64_t reset_at = 0;
        int64_t window_sec = 86400;
    };

    std::vector<BucketRec> collected;
    std::unordered_map<std::string, size_t> seen_idx;

    auto add_bucket = [&](const Json& b, const std::string& fallback_name) {
        if (!b.is_object()) return;
        std::string mid = b.get_string("modelId")
                              .value_or(b.get_string("bucketId")
                                            .value_or(fallback_name));
        if (mid.empty()) return;
        std::string dname = b.get_string("displayName").value_or(mid);

        double frac = 1.0;
        if (auto f = b.get_double("remainingFraction")) {
            frac = std::clamp(*f, 0.0, 1.0);
        } else if (b.contains("resetTime")) {
            frac = 0.0;
        }
        int64_t reset_at = 0;
        if (auto rt = b.get_string("resetTime")) {
            reset_at = parse_iso8601_utc(*rt);
        }
        int64_t win_sec = 86400;
        if (auto win_s = b.get_string("window")) {
            std::string lo = lower_str(*win_s);
            if (lo.find("5h") != std::string::npos) win_sec = 18000;
            else if (lo.find("week") != std::string::npos || lo == "7d") win_sec = 604800;
        }

        if (auto it = seen_idx.find(mid); it != seen_idx.end()) {
            auto& ex = collected[it->second];
            if (frac < ex.remaining_frac) {
                ex.remaining_frac = frac;
                if (reset_at > 0) ex.reset_at = reset_at;
            }
        } else {
            seen_idx[mid] = collected.size();
            collected.push_back(BucketRec{mid, dname, frac, reset_at, win_sec});
        }
    };

    if (const Json* buckets = root->find("buckets"); buckets && buckets->is_array()) {
        for (const auto& b : buckets->as_array()) {
            add_bucket(b, "");
        }
    }
    if (const Json* groups = root->find("groups"); groups && groups->is_array()) {
        for (const auto& g : groups->as_array()) {
            if (!g.is_object()) continue;
            std::string gname = g.get_string("displayName").value_or("");
            if (const Json* gb = g.find("buckets"); gb && gb->is_array()) {
                for (const auto& b : gb->as_array()) {
                    add_bucket(b, gname);
                }
            }
        }
    }

    snap.has_rate_limit = true;
    snap.primary_window.label = "Pro 模型配额";
    snap.secondary_window.label = "Flash 模型配额";

    RateWindow fallback_any;
    fallback_any.label = "Gemini 模型配额";

    for (const auto& rec : collected) {
        std::string lo = lower_str(rec.model_id + " " + rec.display_name);
        RateWindow w = window_from_fraction(rec.remaining_frac, rec.reset_at, fetched_at, rec.window_sec, rec.display_name);

        AdditionalLimit al;
        al.id = rec.model_id;
        al.title = rec.display_name;
        al.limit_reached = (rec.remaining_frac <= 0.001);
        al.allowed = !al.limit_reached;
        al.primary_window = w;
        snap.additional_limits.push_back(std::move(al));

        update_min_window(fallback_any, w);
        if (lo.find("pro") != std::string::npos) {
            update_min_window(snap.primary_window, w);
        } else if (lo.find("flash") != std::string::npos) {
            update_min_window(snap.secondary_window, w);
        }
    }

    if (!snap.primary_window.present && fallback_any.present) {
        snap.primary_window = fallback_any;
    }

    if (snap.primary_window.present && snap.primary_window.remaining_percent() <= 0.1 &&
        (!snap.secondary_window.present || snap.secondary_window.remaining_percent() <= 0.1)) {
        snap.limit_reached = true;
        snap.allowed = false;
    }

    snap.valid = true;
    return snap;
}

UsageSnapshot CodexApi::parse_antigravity_quota_json(
    const Json* summary_json, const Json* models_json, int64_t fetched_at) {
    UsageSnapshot snap;
    snap.provider = Provider::Antigravity;
    snap.fetched_at = fetched_at;
    snap.has_rate_limit = true;

    bool parsed_any = false;
    std::unordered_map<std::string, size_t> seen_limits;

    auto push_limit = [&](const std::string& id, const std::string& title, const RateWindow& w) {
        if (auto it = seen_limits.find(id); it != seen_limits.end()) {
            update_min_window(snap.additional_limits[it->second].primary_window, w);
            snap.additional_limits[it->second].limit_reached =
                snap.additional_limits[it->second].primary_window.remaining_percent() <= 0.1;
            snap.additional_limits[it->second].allowed = !snap.additional_limits[it->second].limit_reached;
            return;
        }
        AdditionalLimit al;
        al.id = id;
        al.title = title;
        al.primary_window = w;
        al.limit_reached = (w.remaining_percent() <= 0.1);
        al.allowed = !al.limit_reached;
        seen_limits[id] = snap.additional_limits.size();
        snap.additional_limits.push_back(std::move(al));
    };

    RateWindow win_5h_gemini;
    win_5h_gemini.label = "Gemini 5h 限额";
    RateWindow win_weekly_gemini;
    win_weekly_gemini.label = "Gemini 周限额";
    RateWindow win_3p;
    win_3p.label = "Claude/GPT 限额";
    RateWindow win_any;
    win_any.label = "Antigravity 配额";

    if (summary_json && summary_json->is_object()) {
        const Json* root = summary_json;
        if (const Json* resp = summary_json->find("response"); resp && resp->is_object()) {
            root = resp;
        }
        if (const Json* groups = root->find("groups"); groups && groups->is_array()) {
            for (const auto& g : groups->as_array()) {
                if (!g.is_object()) continue;
                std::string gname = g.get_string("displayName").value_or("Models");
                std::string glo = lower_str(gname);
                bool is_3p = (glo.find("claude") != std::string::npos ||
                              glo.find("gpt") != std::string::npos ||
                              glo.find("3p") != std::string::npos ||
                              glo.find("third") != std::string::npos);

                if (const Json* buckets = g.find("buckets"); buckets && buckets->is_array()) {
                    for (const auto& b : buckets->as_array()) {
                        if (!b.is_object()) continue;
                        parsed_any = true;
                        std::string bid = b.get_string("bucketId").value_or(b.get_string("modelId").value_or(""));
                        std::string bname = b.get_string("displayName").value_or(bid);
                        std::string win_str = lower_str(b.get_string("window").value_or(bname + " " + bid));
                        bool is_weekly = (win_str.find("week") != std::string::npos || win_str.find("7d") != std::string::npos);
                        int64_t win_sec = is_weekly ? 604800 : 18000;

                        double frac = 1.0;
                        if (auto f = b.get_double("remainingFraction")) {
                            frac = std::clamp(*f, 0.0, 1.0);
                        } else if (b.contains("resetTime")) {
                            frac = 0.0;
                        }
                        int64_t reset_at = 0;
                        if (auto rt = b.get_string("resetTime")) {
                            reset_at = parse_iso8601_utc(*rt);
                        }

                        std::string title = gname + " · " + (is_weekly ? "7d" : "5h");
                        RateWindow w = window_from_fraction(frac, reset_at, fetched_at, win_sec, title);
                        push_limit(!bid.empty() ? bid : title, title, w);

                        update_min_window(win_any, w);
                        if (is_3p) {
                            update_min_window(win_3p, w);
                        } else if (is_weekly) {
                            update_min_window(win_weekly_gemini, w);
                        } else {
                            update_min_window(win_5h_gemini, w);
                        }
                    }
                }
            }
        }
    }

    if (models_json && models_json->is_object()) {
        const Json* root = models_json;
        if (const Json* resp = models_json->find("response"); resp && resp->is_object()) {
            root = resp;
        }
        auto parse_model_entry = [&](const std::string& key, const Json& m) {
            if (!m.is_object()) return;
            const Json* qi = m.find("quotaInfo");
            if (!qi || !qi->is_object()) return;
            parsed_any = true;

            std::string mid = m.get_string("name").value_or(key);
            std::string dname = m.get_string("displayName").value_or(mid);
            std::string lo = lower_str(mid + " " + dname);

            double frac = 1.0;
            if (auto f = qi->get_double("remainingFraction")) {
                frac = std::clamp(*f, 0.0, 1.0);
            } else if (qi->contains("resetTime")) {
                frac = 0.0;
            }
            int64_t reset_at = 0;
            if (auto rt = qi->get_string("resetTime")) {
                reset_at = parse_iso8601_utc(*rt);
            }
            std::string win_str = lower_str(qi->get_string("window").value_or(""));
            bool is_weekly = (win_str.find("week") != std::string::npos || win_str.find("7d") != std::string::npos);
            int64_t win_sec = is_weekly ? 604800 : 18000;

            RateWindow w = window_from_fraction(frac, reset_at, fetched_at, win_sec, dname);
            push_limit("model:" + mid, dname, w);
            update_min_window(win_any, w);

            bool is_3p = (lo.find("claude") != std::string::npos || lo.find("gpt") != std::string::npos ||
                          lo.find("opus") != std::string::npos || lo.find("sonnet") != std::string::npos);
            if (is_3p) {
                update_min_window(win_3p, w);
            } else if (is_weekly) {
                update_min_window(win_weekly_gemini, w);
            } else {
                update_min_window(win_5h_gemini, w);
            }
        };

        if (const Json* models = root->find("models")) {
            if (models->is_object()) {
                for (const auto& [k, v] : models->as_object()) {
                    parse_model_entry(k, v);
                }
            } else if (models->is_array()) {
                for (const auto& item : models->as_array()) {
                    parse_model_entry("", item);
                }
            }
        }
    }

    if (!parsed_any) {
        snap.error = "Antigravity 响应中未包含配额窗口数据";
        return snap;
    }

    snap.primary_window = win_5h_gemini.present ? win_5h_gemini : win_any;
    if (win_weekly_gemini.present) {
        snap.secondary_window = win_weekly_gemini;
    } else if (win_3p.present) {
        snap.secondary_window = win_3p;
    }

    if (snap.primary_window.present && snap.primary_window.remaining_percent() <= 0.1) {
        snap.limit_reached = true;
        snap.allowed = false;
    }

    snap.valid = true;
    return snap;
}

UsageSnapshot CodexApi::parse_codexbar_usage_json(
    const Json& j, Provider provider, int64_t fetched_at) {
    UsageSnapshot snap;
    snap.provider = provider;
    snap.fetched_at = fetched_at;

    const Json* entry = nullptr;
    std::string target_prov = provider_to_string(provider);
    if (j.is_array()) {
        for (const auto& item : j.as_array()) {
            if (!item.is_object()) continue;
            if (!entry) entry = &item;
            if (item.get_string("provider").value_or("") == target_prov) {
                entry = &item;
                break;
            }
        }
    } else if (j.is_object()) {
        entry = &j;
    }

    if (!entry) {
        snap.error = "CLI 未返回配额数据";
        return snap;
    }

    if (const Json* err = entry->find("error"); err && err->is_object()) {
        snap.error = err->get_string("message").value_or("CLI 配额查询失败");
        return snap;
    }

    std::string src = entry->get_string("source").value_or("");
    if (src == "offline") {
        snap.error = entry->get_string("diagnostic").value_or("本机 Antigravity CLI 离线或网络超时，按 [r] 重试");
        return snap;
    }

    const Json* usage = entry->find("usage");
    if (!usage || !usage->is_object()) {
        snap.error = "CLI 返回中缺少 usage 字段";
        return snap;
    }

    if (const Json* id = usage->find("identity"); id && id->is_object()) {
        snap.email = id->get_string("accountEmail")
                         .value_or(id->get_string("email").value_or(""));
        std::string plan = id->get_string("loginMethod")
                               .value_or(id->get_string("planType").value_or(""));
        if (!plan.empty() && plan != "offline" && plan != "cli") {
            snap.plan_type = normalize_google_tier(plan);
        }
    }
    if (snap.plan_type.empty() && provider == Provider::Antigravity) {
        snap.plan_type = "cli";
    }

    std::string primary_lbl = (provider == Provider::Antigravity) ? "Gemini 5h 限额" : "主配额";
    std::string secondary_lbl = (provider == Provider::Antigravity) ? "Claude 5h 限额" : "次配额";
    if (const Json* lbls = entry->find("rateWindowLabels"); lbls && lbls->is_object()) {
        if (auto p = lbls->get_string("primary"); p && !p->empty()) primary_lbl = *p;
        if (auto s = lbls->get_string("secondary"); s && !s->empty()) secondary_lbl = *s;
    }

    snap.has_rate_limit = true;
    snap.primary_window = parse_codexbar_window(usage->find("primary"), fetched_at, primary_lbl);
    snap.secondary_window = parse_codexbar_window(usage->find("secondary"), fetched_at, secondary_lbl);

    RateWindow weekly_gemini;
    if (const Json* extras = usage->find("extraRateWindows"); extras && extras->is_array()) {
        for (const auto& ex : extras->as_array()) {
            if (!ex.is_object()) continue;
            if (ex.get_bool("usageKnown").value_or(true) == false) continue;
            std::string ex_id = ex.get_string("id").value_or("");
            std::string ex_title = ex.get_string("title").value_or(ex_id);
            RateWindow ew = parse_codexbar_window(ex.find("window"), fetched_at, ex_title);
            if (!ew.present) continue;

            AdditionalLimit al;
            al.id = ex_id;
            al.title = ex_title;
            al.primary_window = ew;
            al.limit_reached = (ew.remaining_percent() <= 0.1);
            al.allowed = !al.limit_reached;
            snap.additional_limits.push_back(std::move(al));

            std::string lo = lower_str(ex_id + " " + ex_title);
            if (provider == Provider::Antigravity &&
                lo.find("gemini") != std::string::npos &&
                lo.find("week") != std::string::npos) {
                weekly_gemini = ew;
                weekly_gemini.label = "Gemini 周限额";
            }
        }
    }

    // For Antigravity, prefer Gemini 5h as primary and Gemini weekly as secondary (while Claude windows appear in inspector)
    if (provider == Provider::Antigravity && weekly_gemini.present) {
        snap.secondary_window = weekly_gemini;
    }

    if (!snap.primary_window.present && !snap.secondary_window.present && snap.additional_limits.empty()) {
        snap.error = "CLI 返回中暂无有效配额窗口";
        return snap;
    }

    if (snap.primary_window.present && snap.primary_window.remaining_percent() <= 0.1) {
        snap.limit_reached = true;
        snap.allowed = false;
    }

    snap.valid = true;
    return snap;
}

UsageSnapshot CodexApi::fetch_via_local_cli(Provider provider) {
    UsageSnapshot snap;
    snap.provider = provider;
    snap.fetched_at = now_unix_seconds();

    std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";

    // 1. Official Antigravity CLI (`agy usage --json`) if installed
    if (provider == Provider::Antigravity) {
        std::string agy_bin = find_executable("agy", {home + "/.local/bin/agy",
                                                      "/opt/homebrew/bin/agy",
                                                      "/usr/local/bin/agy"});
        if (!agy_bin.empty()) {
            auto sub = run_subprocess_capture(agy_bin, {"usage", "--json"}, 20000);
            if (sub.ran && !sub.timed_out && sub.exit_code == 0 && !sub.stdout_str.empty()) {
                if (auto j = Json::parse(sub.stdout_str)) {
                    auto parsed = parse_antigravity_quota_json(&(*j), nullptr, snap.fetched_at);
                    if (parsed.valid) return parsed;
                    auto parsed2 = parse_codexbar_usage_json(*j, provider, snap.fetched_at);
                    if (parsed2.valid) return parsed2;
                }
            }
        }
    }

    // 2. Installed CodexBar CLI (`codexbar usage --format json --provider <provider>`)
    std::string cb_bin = find_executable(
        "codexbar",
        {"/opt/homebrew/bin/codexbar",
         "/usr/local/bin/codexbar",
         "/Applications/CodexBar.app/Contents/Helpers/CodexBarCLI"});
    if (!cb_bin.empty()) {
        auto sub = run_subprocess_capture(
            cb_bin,
            {"usage", "--format", "json", "--provider", provider_to_string(provider)},
            28000);
        if (sub.timed_out) {
            snap.error = "本机 CLI 查询超时，请按 [r] 重试";
            return snap;
        }
        if (sub.ran && !sub.stdout_str.empty()) {
            // Find JSON payload start ('[' or '{')
            size_t start = sub.stdout_str.find_first_of("[{");
            if (start != std::string::npos) {
                if (auto j = Json::parse(sub.stdout_str.substr(start))) {
                    return parse_codexbar_usage_json(*j, provider, snap.fetched_at);
                }
            }
        }
    }

    snap.error = "未检测到可用的本机 " + provider_display_name(provider) + " CLI (agy / codexbar)";
    return snap;
}

UsageSnapshot CodexApi::fetch_usage(const AuthCredentials& creds) {
    switch (creds.provider) {
        case Provider::Codex:
            return fetch_codex_usage(creds);
        case Provider::Gemini:
            return fetch_gemini_usage(creds);
        case Provider::Antigravity:
            return fetch_antigravity_usage(creds);
    }
    return fetch_codex_usage(creds);
}

UsageSnapshot CodexApi::fetch_codex_usage(const AuthCredentials& creds) {
    UsageSnapshot snap;
    snap.provider = Provider::Codex;
    snap.fetched_at = now_unix_seconds();

    if (creds.is_api_key_mode()) {
        snap.plan_type = "api";
        snap.error = "API Key 模式无 ChatGPT 订阅窗口";
        return snap;
    }
    if (creds.access_token.empty()) {
        snap.http_status = 401;
        snap.error = "缺少 access_token";
        return snap;
    }

    std::vector<std::string> headers = {
        "Authorization: Bearer " + creds.access_token,
        "Accept: application/json",
    };
    if (!creds.account_id.empty()) {
        headers.push_back("ChatGPT-Account-Id: " + creds.account_id);
    }

    auto http = http_request("https://chatgpt.com/backend-api/wham/usage", false, headers, "");
    snap.http_status = http.status;
    if (!http.ok) {
        snap.error = http.error;
        return snap;
    }
    if (http.status < 200 || http.status >= 300) {
        snap.error = extract_error_detail(http.body, http.status);
        return snap;
    }

    std::string parse_err;
    auto parsed = Json::parse(http.body, &parse_err);
    if (!parsed) {
        snap.error = "用量 JSON 解析失败: " + parse_err;
        return snap;
    }

    auto result = parse_usage_json(*parsed, snap.fetched_at);
    result.http_status = http.status;
    return result;
}

UsageSnapshot CodexApi::fetch_gemini_usage(const AuthCredentials& creds) {
    if (creds.is_local_cli_mode()) {
        return fetch_via_local_cli(Provider::Gemini);
    }

    UsageSnapshot snap;
    snap.provider = Provider::Gemini;
    snap.fetched_at = now_unix_seconds();

    if (creds.is_api_key_mode()) {
        snap.plan_type = "api";
        snap.error = "Gemini API Key 模式按量计费，无个人订阅配额窗口";
        return snap;
    }
    if (creds.access_token.empty()) {
        snap.http_status = 401;
        snap.error = "缺少 Google OAuth access_token";
        return snap;
    }

    const char* ua = "GeminiCLI/0.1.0 (Mac OS; arm64)";
    auto ca = call_load_code_assist(creds.access_token, creds.project_id, "IDE_UNSPECIFIED", ua);
    if (ca.http_status == 401 || ca.http_status == 403) {
        snap.http_status = ca.http_status;
        snap.error = ca.error;
        return snap;
    }

    Json body = Json::object();
    if (!ca.project_id.empty()) {
        body["project"] = ca.project_id;
    }
    std::vector<std::string> headers = {
        "Authorization: Bearer " + creds.access_token,
        "Content-Type: application/json",
        "Accept: application/json",
    };

    auto http = http_request(
        "https://cloudcode-pa.googleapis.com/v1internal:retrieveUserQuota",
        true, headers, body.dump(), ua);
    snap.http_status = http.status;
    if (!http.ok) {
        snap.error = http.error;
        return snap;
    }
    if (http.status < 200 || http.status >= 300) {
        snap.error = extract_error_detail(http.body, http.status);
        return snap;
    }

    std::string parse_err;
    auto parsed = Json::parse(http.body, &parse_err);
    if (!parsed) {
        snap.error = "Gemini 配额 JSON 解析失败: " + parse_err;
        return snap;
    }

    auto result = parse_gemini_quota_json(*parsed, snap.fetched_at);
    result.http_status = http.status;
    result.project_id = ca.project_id;
    result.plan_type = ca.plan_type;
    result.email = fetch_google_email(creds.access_token);
    return result;
}

UsageSnapshot CodexApi::fetch_antigravity_usage(const AuthCredentials& creds) {
    if (creds.is_local_cli_mode()) {
        return fetch_via_local_cli(Provider::Antigravity);
    }

    UsageSnapshot snap;
    snap.provider = Provider::Antigravity;
    snap.fetched_at = now_unix_seconds();

    if (creds.is_api_key_mode()) {
        snap.plan_type = "api";
        snap.error = "API Key 模式无 Antigravity 订阅配额窗口";
        return snap;
    }
    if (creds.access_token.empty()) {
        snap.http_status = 401;
        snap.error = "缺少 Google OAuth access_token";
        return snap;
    }

    const char* ua = "antigravity/1.0.0 (Mac OS; arm64)";
    auto ca = call_load_code_assist(creds.access_token, creds.project_id, "ANTIGRAVITY", ua);
    if (ca.http_status == 401 || ca.http_status == 403) {
        snap.http_status = ca.http_status;
        snap.error = ca.error;
        return snap;
    }

    Json body = Json::object();
    if (!ca.project_id.empty()) {
        body["project"] = ca.project_id;
    }
    std::string body_str = body.dump();
    std::vector<std::string> headers = {
        "Authorization: Bearer " + creds.access_token,
        "Content-Type: application/json",
        "Accept: application/json",
    };

    auto sum_http = http_request(
        "https://cloudcode-pa.googleapis.com/v1internal:retrieveUserQuotaSummary",
        true, headers, body_str, ua);
    auto mod_http = http_request(
        "https://cloudcode-pa.googleapis.com/v1internal:fetchAvailableModels",
        true, headers, body_str, ua);

    std::optional<Json> sum_j;
    std::optional<Json> mod_j;
    if (sum_http.ok && sum_http.status >= 200 && sum_http.status < 300) {
        sum_j = Json::parse(sum_http.body);
    }
    if (mod_http.ok && mod_http.status >= 200 && mod_http.status < 300) {
        mod_j = Json::parse(mod_http.body);
    }

    if (!sum_j && !mod_j) {
        auto q_http = http_request(
            "https://cloudcode-pa.googleapis.com/v1internal:retrieveUserQuota",
            true, headers, body_str, ua);
        if (q_http.ok && q_http.status >= 200 && q_http.status < 300) {
            if (auto qj = Json::parse(q_http.body)) {
                auto res = parse_gemini_quota_json(*qj, snap.fetched_at);
                res.provider = Provider::Antigravity;
                res.http_status = q_http.status;
                res.project_id = ca.project_id;
                res.plan_type = ca.plan_type;
                res.email = fetch_google_email(creds.access_token);
                return res;
            }
        }
        snap.http_status = (mod_http.status != 0) ? mod_http.status : sum_http.status;
        if (!mod_http.ok && !sum_http.ok) {
            snap.error = !mod_http.error.empty() ? mod_http.error : sum_http.error;
        } else {
            snap.error = (mod_http.status != 0)
                             ? extract_error_detail(mod_http.body, mod_http.status)
                             : extract_error_detail(sum_http.body, sum_http.status);
        }
        return snap;
    }

    auto result = parse_antigravity_quota_json(
        sum_j ? &(*sum_j) : nullptr,
        mod_j ? &(*mod_j) : nullptr,
        snap.fetched_at);
    result.http_status = (sum_j ? sum_http.status : mod_http.status);
    result.project_id = ca.project_id;
    result.plan_type = ca.plan_type;
    result.email = fetch_google_email(creds.access_token);
    return result;
}

TokenResponse CodexApi::refresh_token(const AuthCredentials& creds) {
    TokenResponse resp;
    if (creds.is_local_cli_mode()) {
        resp.error = "本机 CLI 会话由 Antigravity / agy 自动管理登录态";
        return resp;
    }
    if (creds.refresh_token.empty()) {
        resp.error = "该账号未保存 refresh_token，请重新登录";
        return resp;
    }

    if (creds.provider == Provider::Codex) {
        std::string issuer = trim_trailing_slash(
            creds.oauth_issuer.empty() ? "https://auth.openai.com" : creds.oauth_issuer);
        std::string client_id =
            creds.oauth_client_id.empty() ? "app_EMoamEEZ73f0CkXaXp7hrann" : creds.oauth_client_id;

        std::string url = issuer + "/oauth/token";
        std::string body = "grant_type=refresh_token"
                           "&refresh_token=" + url_encode(creds.refresh_token) +
                           "&client_id=" + url_encode(client_id);

        std::vector<std::string> headers = {
            "Content-Type: application/x-www-form-urlencoded",
            "Accept: application/json",
        };
        return parse_token_http_response(http_request(url, true, headers, body));
    }

    // Google OAuth token refresh (Gemini CLI & Antigravity)
    std::string client_id = creds.oauth_client_id;
    std::string client_secret = creds.oauth_client_secret;
    if (client_id.empty()) {
        client_id = (creds.provider == Provider::Gemini)
                        ? "681255809395-oo8ft2oprdrnp9e3aqf6av3hmdib135j.apps.googleusercontent.com"
                        : "1071006060591-tmhssin2h21lcre235vtolojh4g403ep.apps.googleusercontent.com";
    }
    try_resolve_google_oauth_client(creds.provider, client_id, client_secret);

    std::string body = "grant_type=refresh_token"
                       "&refresh_token=" + url_encode(creds.refresh_token) +
                       "&client_id=" + url_encode(client_id);
    if (!client_secret.empty()) {
        body += "&client_secret=" + url_encode(client_secret);
    }

    std::vector<std::string> headers = {
        "Content-Type: application/x-www-form-urlencoded",
        "Accept: application/json",
    };
    auto res = parse_token_http_response(
        http_request("https://oauth2.googleapis.com/token", true, headers, body));
    if (!res.ok && client_secret.empty() &&
        res.error.find("client_secret") != std::string::npos) {
        if (creds.provider == Provider::Gemini) {
            res.error = "Gemini Token 已过期且缺少 OAuth client_secret；请运行 npx @google/gemini-cli 重新登录，或安装 gemini-cli / 设置 GEMINI_OAUTH_CLIENT_SECRET";
        } else {
            res.error = "Antigravity Token 已过期且缺少 OAuth client_secret；请设置 ANTIGRAVITY_OAUTH_CLIENT_SECRET 或使用本机 CLI 会话";
        }
    }
    return res;
}

TokenResponse CodexApi::exchange_authorization_code(
    const std::string& token_url,
    const std::string& client_id,
    const std::string& client_secret,
    const std::string& code,
    const std::string& redirect_uri,
    const std::string& code_verifier) {
    std::string body = "grant_type=authorization_code"
                       "&code=" + url_encode(code) +
                       "&redirect_uri=" + url_encode(redirect_uri) +
                       "&client_id=" + url_encode(client_id) +
                       "&code_verifier=" + url_encode(code_verifier);
    if (!client_secret.empty()) {
        body += "&client_secret=" + url_encode(client_secret);
    }

    std::vector<std::string> headers = {
        "Content-Type: application/x-www-form-urlencoded",
        "Accept: application/json",
    };

    return parse_token_http_response(http_request(token_url, true, headers, body));
}

} // namespace codex
