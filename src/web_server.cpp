#include "web_server.h"
#include "config.h"
#include "tg_client.h"

#include "httplib.h"
#include "json.hpp"

#include <mutex>
#include <condition_variable>
#include <future>
#include <cstdio>

using json = nlohmann::json;
using namespace httplib;

namespace plusbot {

static WebServer g_web;
WebServer& web() { return g_web; }

WebServer::WebServer() {}
WebServer::~WebServer() { stop(); }

// Собственный base64 decoder (не зависим от внутренностей httplib)
static std::string b64_decode(const std::string& in) {
    static const int T[256] = {
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,
        -1,-1,-1,-1,-1,-1,-1,-1,-1,-1,-1,62,-1,-1,-1,63,
        52,53,54,55,56,57,58,59,60,61,-1,-1,-1,-1,-1,-1,
        -1, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9,10,11,12,13,14,
        15,16,17,18,19,20,21,22,23,24,25,-1,-1,-1,-1,-1,
        -1,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,
        41,42,43,44,45,46,47,48,49,50,51,-1,-1,-1,-1,-1
    };
    std::string out;
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        if (T[c] == -1) break;
        val = (val << 6) | T[c];
        valb += 6;
        if (valb >= 0) {
            out.push_back(char((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

// Basic auth check
static bool check_auth(const Request& req) {
    const Config& c = config();
    if (c.web_pass.empty()) return true;  // пустой пароль = открыто (первый старт)

    auto h = req.get_header_value("Authorization");
    const std::string prefix = "Basic ";
    if (h.rfind(prefix, 0) != 0) return false;

    // Декод base64 "user:pass"
    std::string decoded = b64_decode(h.substr(prefix.size()));
    auto colon = decoded.find(':');
    if (colon == std::string::npos) return false;

    std::string u = decoded.substr(0, colon);
    std::string p = decoded.substr(colon + 1);
    return u == c.web_user && p == c.web_pass;
}

static void set_auth_required(Response& res) {
    res.status = 401;
    res.set_header("WWW-Authenticate", "Basic realm=\"plusbot\"");
    res.set_content("auth required", "text/plain");
}

// Авторизационный middleware-wrapper
static std::function<void(const Request&, Response&)>
with_auth(std::function<void(const Request&, Response&)> h) {
    return [h = std::move(h)](const Request& req, Response& res) {
        if (!check_auth(req)) { set_auth_required(res); return; }
        try { h(req, res); }
        catch (const std::exception& e) {
            res.status = 500;
            json j = {{"error", e.what()}};
            res.set_content(j.dump(), "application/json");
        }
    };
}

// === Хелпер: ждём ответ от TDLib callback максимум timeout_ms и возвращаем JSON как строку
static std::string tdlib_await(
    std::function<void(TgClient::SearchCallback)> fn,
    int timeout_ms = 5000)
{
    std::mutex mu;
    std::condition_variable cv;
    std::string result;
    bool done = false;

    fn([&](const std::string& j) {
        std::lock_guard<std::mutex> g(mu);
        result = j;
        done = true;
        cv.notify_all();
    });

    std::unique_lock<std::mutex> lk(mu);
    cv.wait_for(lk, std::chrono::milliseconds(timeout_ms), [&]{ return done; });
    return done ? result : std::string("{\"error\":\"timeout\"}");
}

void WebServer::run(int port) {
    Server srv;

    // === Статика ===
    srv.set_mount_point("/", "/opt/plusbot/web");

    // === /api/status — общее состояние ===
    srv.Get("/api/status", with_auth([](const Request&, Response& res) {
        const Config& c = config();
        json j = {
            {"active", c.active.load()},
            {"response_text", c.response_text},
            {"test_dm_mode", c.test_dm_mode.load()},
            {"test_dm_min",  c.test_dm_min.load()},
            {"test_dm_max",  c.test_dm_max.load()},
            {"auth_state",   static_cast<int>(tg().auth_state())},
            {"reactions_sent", tg().reactions_sent()},
            {"updates_seen",   tg().updates_seen()},
            {"last_latency_us", tg().last_latency_us()},
            {"rules_count", c.rules.size()}
        };
        res.set_content(j.dump(), "application/json");
    }));

    // === /api/toggle — вкл/выкл бота ===
    srv.Post("/api/toggle", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        bool v = j.value("active", false);
        config().set_active(v);
        res.set_content(json{{"ok", true}, {"active", v}}.dump(), "application/json");
    }));

    // === /api/response_text ===
    srv.Post("/api/response_text", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        std::string t = j.value("text", "+");
        config().set_response_text(t);
        res.set_content(json{{"ok", true}, {"text", t}}.dump(), "application/json");
    }));

    // === /api/test_dm — настройка тестового режима ===
    srv.Post("/api/test_dm/mode", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        config().set_test_dm_mode(j.value("enabled", false));
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    }));

    srv.Post("/api/test_dm/range", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        int64_t mn = j.value("min_sum", (int64_t)0);
        int64_t mx = j.value("max_sum", (int64_t)1000000000);
        config().set_test_dm_range(mn, mx);
        res.set_content(json{{"ok", true}, {"min_sum", mn}, {"max_sum", mx}}.dump(), "application/json");
    }));

        srv.Post("/api/test_dm/add_user", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        int64_t uid = j.value("user_id", (int64_t)0);
        if (uid == 0) { res.status = 400; return; }
        config().add_test_dm_user(uid);
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    }));

    srv.Post("/api/test_dm/remove_user", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        config().remove_test_dm_user(j.value("user_id", (int64_t)0));
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    }));

    srv.Get("/api/test_dm/users", with_auth([](const Request&, Response& res) {
        json arr = json::array();
        for (auto u : config().test_dm_users) arr.push_back(u);
        res.set_content(json{{"users", arr}}.dump(), "application/json");
    }));

    // === /api/rules — список правил (чаты под слежением) ===
    srv.Get("/api/rules", with_auth([](const Request&, Response& res) {
        json arr = json::array();
        for (const auto& [cid, r] : config().rules) {
            json users = json::array();
            for (auto u : r.user_ids) users.push_back(u);
            arr.push_back({
                {"chat_id", r.chat_id},
                {"title",   r.title},
                {"min_sum", r.min_sum},
                {"max_sum", r.max_sum},
                {"users",   users}
            });
        }
        res.set_content(json{{"rules", arr}}.dump(), "application/json");
    }));

    srv.Post("/api/rules/add", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        ChatRule r;
        r.chat_id = j.at("chat_id").get<int64_t>();
        r.title   = j.value("title", "");
        r.min_sum = j.value("min_sum", (int64_t)0);
        r.max_sum = j.value("max_sum", (int64_t)1000000000);
        config().upsert_rule(r);
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    }));

    srv.Post("/api/rules/remove", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        config().remove_rule(j.at("chat_id").get<int64_t>());
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    }));

    srv.Post("/api/rules/range", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        int64_t cid = j.at("chat_id").get<int64_t>();
        int64_t mn  = j.value("min_sum", (int64_t)0);
        int64_t mx  = j.value("max_sum", (int64_t)1000000000);
        config().update_range(cid, mn, mx);
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    }));

    srv.Post("/api/rules/add_user", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        config().add_user_to_rule(
            j.at("chat_id").get<int64_t>(),
            j.at("user_id").get<int64_t>());
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    }));

    srv.Post("/api/rules/remove_user", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        config().remove_user_from_rule(
            j.at("chat_id").get<int64_t>(),
            j.at("user_id").get<int64_t>());
        res.set_content(json{{"ok", true}}.dump(), "application/json");
    }));

    // === /api/reload_chats — попросить TDLib подгрузить список чатов ===
    srv.Post("/api/reload_chats", with_auth([](const Request&, Response& res) {
        tg().reload_chats();
        res.set_content("{\"ok\":true}", "application/json");
    }));

        // === /api/search_chats?q=... — поиск чатов по названию через TDLib ===
    srv.Get("/api/search_chats", with_auth([](const Request& req, Response& res) {
        std::string q = req.get_param_value("q");
        if (q.empty()) { res.set_content("{\"chats\":[]}", "application/json"); return; }

        std::string td_json = tdlib_await([&](TgClient::SearchCallback cb) {
            tg().search_chats(q, cb);
        });

        // TDLib возвращает { "@type":"chats", "chat_ids":[...], "total_count":N }
        // Для удобства UI — отдаём сырой ответ, фронт сам разберёт.
        res.set_content(td_json, "application/json");
    }));

    // === /api/chat_members?chat_id=... — участники чата ===
    srv.Get("/api/chat_members", with_auth([](const Request& req, Response& res) {
        int64_t cid = 0;
        try { cid = std::stoll(req.get_param_value("chat_id")); } catch (...) {}
        if (cid == 0) { res.set_content("{\"members\":[]}", "application/json"); return; }

        std::string td_json = tdlib_await([&](TgClient::SearchCallback cb) {
            tg().get_chat_members(cid, cb);
        });
        res.set_content(td_json, "application/json");
    }));

    // === /api/chat_info?chat_id=... — базовая инфа о чате (тип, basic_group_id/supergroup_id) ===
    srv.Get("/api/chat_info", with_auth([](const Request& req, Response& res) {
        int64_t cid = 0;
        try { cid = std::stoll(req.get_param_value("chat_id")); } catch (...) {}
        if (cid == 0) { res.set_content("{\"error\":\"bad_chat_id\"}", "application/json"); return; }
        tg().open_chat(cid);
        std::string td_json = tdlib_await([&](TgClient::SearchCallback cb) {
            tg().get_chat_members(cid, cb);
        });
        std::printf("[chat_info] cid=%lld -> %s\n", (long long)cid, td_json.c_str());
        res.set_content(td_json, "application/json");
    }));

    // === /api/basic_group_members?group_id=... ===
    srv.Get("/api/basic_group_members", with_auth([](const Request& req, Response& res) {
        int32_t gid = 0;
        try { gid = std::stoi(req.get_param_value("group_id")); } catch (...) {}
        std::printf("[bgm] group_id received: %d (raw: '%s')\n", gid, req.get_param_value("group_id").c_str());
        if (gid == 0) { res.set_content("{\"error\":\"bad_group_id\"}", "application/json"); return; }
        std::string td_json = tdlib_await([&](TgClient::SearchCallback cb) {
            tg().get_basic_group_members(gid, cb);
        });
        std::printf("[bgm] gid=%d -> %s\n", gid, td_json.c_str());
        res.set_content(td_json, "application/json");
    }));

    // === /api/supergroup_members?supergroup_id=... ===
    srv.Get("/api/supergroup_members", with_auth([](const Request& req, Response& res) {
        int64_t sgid = 0;
        try { sgid = std::stoll(req.get_param_value("supergroup_id")); } catch (...) {}
        if (sgid == 0) { res.set_content("{\"error\":\"bad_supergroup_id\"}", "application/json"); return; }
        std::string td_json = tdlib_await([&](TgClient::SearchCallback cb) {
            tg().get_supergroup_members(sgid, cb);
        });
        res.set_content(td_json, "application/json");
    }));

    // === /api/resolve_username?u=name — найти юзера по @username ===
    srv.Get("/api/resolve_username", with_auth([](const Request& req, Response& res) {
        std::string u = req.get_param_value("u");
        if (u.empty()) { res.set_content("{\"error\":\"empty\"}", "application/json"); return; }
        // убираем ведущий @
        if (u[0] == '@') u.erase(0, 1);
        std::string td_json = tdlib_await([&](TgClient::SearchCallback cb) {
            tg().search_public_chat(u, cb);
        });
        res.set_content(td_json, "application/json");
    }));

        // === /api/user?user_id=... — инфа по юзеру (имя, username) ===
    srv.Get("/api/user", with_auth([](const Request& req, Response& res) {
        int64_t uid = 0;
        try { uid = std::stoll(req.get_param_value("user_id")); } catch (...) {}
        if (uid == 0) { res.set_content("{\"error\":\"bad_user_id\"}", "application/json"); return; }
        std::string td_json = tdlib_await([&](TgClient::SearchCallback cb) {
            tg().get_user(uid, cb);
        });
        res.set_content(td_json, "application/json");
    }));

        // === Авторизация в Telegram ===
    srv.Post("/api/auth/phone", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        std::string phone = j.value("phone", "");
        tg().send_phone(phone);
        res.set_content("{\"ok\":true}", "application/json");
    }));

    srv.Post("/api/auth/code", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        tg().send_code(j.value("code", ""));
        res.set_content("{\"ok\":true}", "application/json");
    }));

    srv.Post("/api/auth/password", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        tg().send_password(j.value("password", ""));
        res.set_content("{\"ok\":true}", "application/json");
    }));

    srv.Post("/api/auth/logout", with_auth([](const Request&, Response& res) {
        tg().logout();
        res.set_content("{\"ok\":true}", "application/json");
    }));

    // === Смена пароля веб-панели ===
    srv.Post("/api/set_web_pass", with_auth([](const Request& req, Response& res) {
        auto j = json::parse(req.body);
        std::string np = j.value("password", "");
        if (np.empty()) { res.status = 400; res.set_content("{\"error\":\"empty\"}", "application/json"); return; }
        config().set_web_pass(np);
        res.set_content("{\"ok\":true}", "application/json");
    }));

    std::printf("[web] listening on :%d\n", port);
    srv.listen("0.0.0.0", port);
}

void WebServer::start(int port) {
    if (running_.exchange(true)) return;
    thread_ = std::thread([this, port] { run(port); });
}

void WebServer::stop() {
    running_.store(false);
    // httplib::Server::stop() сложно без ссылки — для MVP оставляем join через завершение процесса
}

} // namespace plusbot
