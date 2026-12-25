#include "codex_api.hpp"
#include "crypto.hpp"

#include <algorithm>
#include <curl/curl.h>

namespace codex {

namespace {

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
                        const std::string& post_body) {
    HttpResult res;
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
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "codex_cli_rs/0.0.0 (Mac OS; arm64)");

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
                    if (auto c = err->get_string("code")) return *c;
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
    if (resp.access_token.empty()) {
        resp.error = "OAuth 响应缺少 access_token";
        return resp;
    }
    resp.ok = true;
    return resp;
}

} // namespace

void CodexApi::global_init() {
    curl_global_init(CURL_GLOBAL_DEFAULT);
}

void CodexApi::global_cleanup() {
    curl_global_cleanup();
}

UsageSnapshot CodexApi::parse_usage_json(const Json& j, int64_t fetched_at) {
    UsageSnapshot snap;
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

UsageSnapshot CodexApi::fetch_usage(const AuthCredentials& creds) {
    UsageSnapshot snap;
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

TokenResponse CodexApi::refresh_token(const AuthCredentials& creds) {
    TokenResponse resp;
    if (creds.refresh_token.empty()) {
        resp.error = "该账号未保存 refresh_token，请重新登录";
        return resp;
    }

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

    auto http = http_request(url, true, headers, body);
    return parse_token_http_response(http);
}

TokenResponse CodexApi::exchange_authorization_code(
    const std::string& issuer,
    const std::string& client_id,
    const std::string& code,
    const std::string& redirect_uri,
    const std::string& code_verifier) {
    std::string clean_issuer = trim_trailing_slash(issuer.empty() ? "https://auth.openai.com" : issuer);
    std::string clean_client = client_id.empty() ? "app_EMoamEEZ73f0CkXaXp7hrann" : client_id;
    std::string url = clean_issuer + "/oauth/token";

    std::string body = "grant_type=authorization_code"
                       "&code=" + url_encode(code) +
                       "&redirect_uri=" + url_encode(redirect_uri) +
                       "&client_id=" + url_encode(clean_client) +
                       "&code_verifier=" + url_encode(code_verifier);

    std::vector<std::string> headers = {
        "Content-Type: application/x-www-form-urlencoded",
        "Accept: application/json",
    };

    auto http = http_request(url, true, headers, body);
    return parse_token_http_response(http);
}

} // namespace codex
