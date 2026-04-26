#include "tg_client.h"
#include "config.h"
#include "filter.h"

#include "json.hpp"

#include <td/telegram/td_json_client.h>

#include <chrono>
#include <cstdio>
#include <unordered_map>
#include <mutex>
#include <cstring>

using json = nlohmann::json;
using namespace std::chrono;

namespace plusbot {

static TgClient g_tg;
TgClient& tg() { return g_tg; }

TgClient::TgClient() {}
TgClient::~TgClient() { stop(); }

int64_t TgClient::next_extra() {
    return extra_counter_.fetch_add(1, std::memory_order_relaxed);
}

void TgClient::start() {
    if (running_.exchange(true)) return;
    client_ = td_json_client_create();
    thread_ = std::thread([this] { run(); });
}

void TgClient::stop() {
    if (!running_.exchange(false)) return;
    if (thread_.joinable()) thread_.join();
    if (client_) {
        td_json_client_destroy(client_);
        client_ = nullptr;
    }
}

void TgClient::send_raw(const std::string& request) {
    if (client_) td_json_client_send(client_, request.c_str());
}

void TgClient::run() {
    // Настраиваем базовые параметры TDLib сразу при старте
    {
        json req = {
            {"@type", "setLogVerbosityLevel"},
            {"new_verbosity_level", 1}
        };
        send_raw(req.dump());
    }

    while (running_.load()) {
        // timeout=0 — не блокируемся, возвращаемся сразу если нет апдейта.
        // Это busy-wait, зато минимальная задержка. CPU греется — пофиг, у нас один поток.
        const char* resp = td_json_client_receive(client_, 0.0);
        if (!resp) {
            // Чуть подремлем, чтобы не жрать 100% CPU в пустоте
            std::this_thread::sleep_for(microseconds(100));
            continue;
        }
        handle_update(resp);
    }
}

void TgClient::handle_update(const char* raw) {
    updates_seen_.fetch_add(1, std::memory_order_relaxed);
    auto t0 = steady_clock::now();

    json j;
    try {
        j = json::parse(raw);
    } catch (...) {
        return;
    }

    const std::string type = j.value("@type", "");

    // === Авторизация ===
    if (type == "updateAuthorizationState") {
        const auto& state = j["authorization_state"];
        const std::string st = state.value("@type", "");

        if (st == "authorizationStateWaitTdlibParameters") {
            auth_state_.store(AuthState::WaitTdlibParams);
            Config& c = config();
            json params = {
                {"@type", "setTdlibParameters"},
                {"database_directory", "/opt/plusbot/data/tdlib"},
                {"files_directory",    "/opt/plusbot/data/tdlib/files"},
                {"use_file_database",      false},
                {"use_chat_info_database", true},
                {"use_message_database",   false},
                {"use_secret_chats",       false},
                {"api_id",    c.api_id},
                {"api_hash",  c.api_hash},
                {"system_language_code", "en"},
                {"device_model",         "PlusBot"},
                {"system_version",       "Linux"},
                {"application_version",  "1.0"}
            };
            send_raw(params.dump());
        }
        else if (st == "authorizationStateWaitPhoneNumber") {
            auth_state_.store(AuthState::WaitPhoneNumber);
            Config& c = config();
            if (!c.phone.empty()) {
                json req = {
                    {"@type", "setAuthenticationPhoneNumber"},
                    {"phone_number", c.phone}
                };
                send_raw(req.dump());
            }
        }
        else if (st == "authorizationStateWaitCode") {
            auth_state_.store(AuthState::WaitCode);
        }
        else if (st == "authorizationStateWaitPassword") {
            auth_state_.store(AuthState::WaitPassword);
        }
        else if (st == "authorizationStateReady") {
            auth_state_.store(AuthState::Ready);
            std::printf("[tg] READY\n");
            // Просим TDLib подгрузить весь список чатов в локальный кеш —
            // без этого searchChats возвращает пусто.
            json req1 = {
                {"@type", "loadChats"},
                {"chat_list", {{"@type", "chatListMain"}}},
                {"limit", 500}
            };
            send_raw(req1.dump());
            json req2 = {
                {"@type", "loadChats"},
                {"chat_list", {{"@type", "chatListArchive"}}},
                {"limit", 500}
            };
            send_raw(req2.dump());
            std::printf("[tg] requested loadChats (main+archive)\n");
        }
        else if (st == "authorizationStateLoggingOut") {
            auth_state_.store(AuthState::LoggingOut);
        }
        else if (st == "authorizationStateClosed") {
            auth_state_.store(AuthState::Closed);
        }
        return;
    }

    // === Callback по @extra (поиск чатов, мемберов) ===
    if (j.contains("@extra")) {
        int64_t ex = 0;
        try { ex = std::stoll(j["@extra"].get<std::string>()); } catch (...) {}
        if (ex != 0) {
            PendingCb cb;
            {
                std::lock_guard<std::mutex> g(cb_mu_);
                auto it = pending_cb_.find(ex);
                if (it != pending_cb_.end()) {
                    cb = std::move(it->second);
                    pending_cb_.erase(it);
                }
            }
            if (cb.cb) cb.cb(raw);
            return;
        }
    }

    // === Хот-путь: новое сообщение ===
    if (type == "updateNewMessage") {
        const auto& m = j["message"];
        int64_t chat_id = m.value("chat_id", (int64_t)0);

        // sender
        int64_t user_id = 0;
        if (m.contains("sender_id")) {
            const auto& s = m["sender_id"];
            if (s.value("@type", "") == "messageSenderUser") {
                user_id = s.value("user_id", (int64_t)0);
            }
        }
        if (user_id == 0) return;

        // Игнорим свои сообщения (чтоб бот не реагировал на собственные "+")
        if (m.value("is_outgoing", false)) return;

        // content
        std::string text;
        bool is_text = false;
        if (m.contains("content")) {
            const auto& c = m["content"];
            if (c.value("@type", "") == "messageText") {
                if (c.contains("text")) text = c["text"].value("text", "");
                is_text = true;
            }
        }
        if (!is_text || text.empty()) return;

        // is_private — определяем по chat_id: >0 = личка, <0 = группа/канал
        bool is_private = (chat_id > 0);

        // === FILTER ===
        FilterDecision d = decide(chat_id, user_id, is_private, text);
        if (!d.should_react) return;

        // === SEND (fire-and-forget) ===
        const std::string& reply = config().response_text;
        json req = {
            {"@type", "sendMessage"},
            {"chat_id", chat_id},
            {"input_message_content", {
                {"@type", "inputMessageText"},
                {"text", {
                    {"@type", "formattedText"},
                    {"text", reply}
                }}
            }}
        };
        send_raw(req.dump());
        reactions_sent_.fetch_add(1, std::memory_order_relaxed);

        auto t1 = steady_clock::now();
        int64_t us = duration_cast<microseconds>(t1 - t0).count();
        last_latency_us_.store(us, std::memory_order_relaxed);

        std::printf("[react] chat=%lld user=%lld sum=%lld latency=%lld us text=\"%.60s\"\n",
                    (long long)chat_id, (long long)user_id,
                    (long long)d.matched_sum, (long long)us, text.c_str());
    }
}

void TgClient::send_phone(const std::string& phone) {
    json req = {
        {"@type", "setAuthenticationPhoneNumber"},
        {"phone_number", phone}
    };
    send_raw(req.dump());
}

void TgClient::send_code(const std::string& code) {
    json req = {
        {"@type", "checkAuthenticationCode"},
        {"code", code}
    };
    send_raw(req.dump());
}

void TgClient::send_password(const std::string& password) {
    json req = {
        {"@type", "checkAuthenticationPassword"},
        {"password", password}
    };
    send_raw(req.dump());
}

void TgClient::logout() {
    json req = {{"@type", "logOut"}};
    send_raw(req.dump());
}

void TgClient::send_text(int64_t chat_id, const std::string& text) {
    json req = {
        {"@type", "sendMessage"},
        {"chat_id", chat_id},
        {"input_message_content", {
            {"@type", "inputMessageText"},
            {"text", {
                {"@type", "formattedText"},
                {"text", text}
            }}
        }}
    };
    send_raw(req.dump());
}

void TgClient::reload_chats() {
    json a = {{"@type", "loadChats"}, {"chat_list", {{"@type", "chatListMain"}}}, {"limit", 500}};
    send_raw(a.dump());
    json b = {{"@type", "loadChats"}, {"chat_list", {{"@type", "chatListArchive"}}}, {"limit", 500}};
    send_raw(b.dump());
}

void TgClient::search_chats(const std::string& query, SearchCallback cb) {
    int64_t ex = next_extra();
    {
        std::lock_guard<std::mutex> g(cb_mu_);
        pending_cb_[ex] = {std::move(cb)};
    }
    json req = {
        {"@type", "searchChats"},
        {"query", query},
        {"limit", 20},
        {"@extra", std::to_string(ex)}
    };
    send_raw(req.dump());
}

void TgClient::get_chat_members(int64_t chat_id, SearchCallback cb) {
    int64_t ex = next_extra();
    {
        std::lock_guard<std::mutex> g(cb_mu_);
        pending_cb_[ex] = {std::move(cb)};
    }
    // Для веб-панели проще всего дёрнуть getChat — он вернёт объект чата,
    // в котором есть поле type с базовой информацией. Далее фронт или
    // веб-бэкенд по типу чата вызовет getBasicGroupFullInfo или
    // getSupergroupMembers через отдельные ручки.
    json req = {
        {"@type", "getChat"},
        {"chat_id", chat_id},
        {"@extra", std::to_string(ex)}
    };
    send_raw(req.dump());
}

void TgClient::get_basic_group_members(int32_t group_id, SearchCallback cb) {
    int64_t ex = next_extra();
    {
        std::lock_guard<std::mutex> g(cb_mu_);
        pending_cb_[ex] = {std::move(cb)};
    }
    json req = {
        {"@type", "getBasicGroupFullInfo"},
        {"basic_group_id", group_id},
        {"@extra", std::to_string(ex)}
    };
    send_raw(req.dump());
}

void TgClient::get_supergroup_members(int64_t supergroup_id, SearchCallback cb) {
    int64_t ex = next_extra();
    {
        std::lock_guard<std::mutex> g(cb_mu_);
        pending_cb_[ex] = {std::move(cb)};
    }
    json req = {
        {"@type", "getSupergroupMembers"},
        {"supergroup_id", supergroup_id},
        {"filter", {{"@type", "supergroupMembersFilterRecent"}}},
        {"offset", 0},
        {"limit", 200},
        {"@extra", std::to_string(ex)}
    };
    send_raw(req.dump());
}

void TgClient::search_public_chat(const std::string& username, SearchCallback cb) {
    int64_t ex = next_extra();
    {
        std::lock_guard<std::mutex> g(cb_mu_);
        pending_cb_[ex] = {std::move(cb)};
    }
    json req = {
        {"@type", "searchPublicChat"},
        {"username", username},
        {"@extra", std::to_string(ex)}
    };
    send_raw(req.dump());
}

void TgClient::open_chat(int64_t chat_id) {
    json req = {{"@type", "openChat"}, {"chat_id", chat_id}};
    send_raw(req.dump());
}

void TgClient::get_user(int64_t user_id, SearchCallback cb) {
    int64_t ex = next_extra();
    {
        std::lock_guard<std::mutex> g(cb_mu_);
        pending_cb_[ex] = {std::move(cb)};
    }
    json req = {
        {"@type", "getUser"},
        {"user_id", user_id},
        {"@extra", std::to_string(ex)}
    };
    send_raw(req.dump());
}

} // namespace plusbot
