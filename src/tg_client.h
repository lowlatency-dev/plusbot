#pragma once

#include <string>
#include <atomic>
#include <thread>
#include <functional>
#include <cstdint>

namespace plusbot {

// Состояние авторизации — для веб-UI
enum class AuthState {
    Unknown,
    WaitTdlibParams,
    WaitPhoneNumber,
    WaitCode,          // ждём код из SMS/Telegram
    WaitPassword,      // ждём облачный пароль (2FA)
    Ready,
    LoggingOut,
    Closed,
};

class TgClient {
public:
    TgClient();
    ~TgClient();

    // Запуск фонового потока receiver. Неблокирующий.
    void start();

    // Мягкая остановка
    void stop();

    // Текущее состояние авторизации
    AuthState auth_state() const { return auth_state_.load(); }

    // Методы авторизации — дёргает веб-панель
    void send_phone(const std::string& phone);
    void send_code(const std::string& code);
    void send_password(const std::string& password);
    void logout();

    // Отправка "+" (или любого текста) в чат. Fire-and-forget.
    void send_text(int64_t chat_id, const std::string& text);

    // Поиск чата по названию (для UI добавления чатов).
    // Результат придёт через callback.
    using SearchCallback = std::function<void(const std::string& json)>;
    void reload_chats();
    void search_chats(const std::string& query, SearchCallback cb);

    // Получить список участников чата (для UI выбора юзеров)
    void get_chat_members(int64_t chat_id, SearchCallback cb);
    void get_basic_group_members(int32_t group_id, SearchCallback cb);
    void get_supergroup_members(int64_t supergroup_id, SearchCallback cb);
    void get_user(int64_t user_id, SearchCallback cb);
    void open_chat(int64_t chat_id);   // подсказать TDLib, что чат активно используется
    void search_public_chat(const std::string& username, SearchCallback cb);

    // Статистика для веб-панели
    uint64_t reactions_sent() const { return reactions_sent_.load(); }
    uint64_t updates_seen()  const { return updates_seen_.load(); }
    int64_t  last_latency_us() const { return last_latency_us_.load(); }

private:
    void run();                          // главный цикл
    void handle_update(const char* json); // обработка одного апдейта
    void send_raw(const std::string& request);
    int64_t next_extra();

    void* client_ = nullptr;  // void* чтобы не тянуть td_json_client.h в header
    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<AuthState> auth_state_{AuthState::Unknown};

    std::atomic<int64_t> extra_counter_{1};
    std::atomic<uint64_t> reactions_sent_{0};
    std::atomic<uint64_t> updates_seen_{0};
    std::atomic<int64_t>  last_latency_us_{0};

    // Pending callbacks by @extra id
    struct PendingCb {
        SearchCallback cb;
    };
    std::mutex cb_mu_;
    std::unordered_map<int64_t, PendingCb> pending_cb_;
};

TgClient& tg();

} // namespace plusbot
