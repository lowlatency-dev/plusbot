#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <atomic>
#include <cstdint>
#include <sqlite3.h>

namespace plusbot {

// Правило для одного чата: min/max диапазон сумм
struct ChatRule {
    int64_t chat_id;
    std::string title;              // человеческое название, для UI
    int64_t min_sum = 0;
    int64_t max_sum = 1000000000;
    std::unordered_set<int64_t> user_ids;  // на чьи сообщения реагируем
};

// Всё состояние бота в памяти. Всё доступно через Config.
class Config {
public:
    // === Telegram креды ===
    int32_t     api_id = 0;
    std::string api_hash;
    std::string phone;

    // === Работа ===
    std::atomic<bool> active{false};       // главный тумблер
    std::string       response_text = "+"; // что отправлять
    std::atomic<bool> test_dm_mode{true};  // реагировать на ЛС (для тестов с другом)
    std::unordered_set<int64_t> test_dm_users;  // в ЛС с этими юзерами реагируем (тестовый режим)
    std::atomic<int64_t> test_dm_min{0};
    std::atomic<int64_t> test_dm_max{1000000000};

    // === Правила по чатам ===
    // map: chat_id -> ChatRule
    std::unordered_map<int64_t, ChatRule> rules;

    // === Веб-панель ===
    std::string web_user = "admin";
    std::string web_pass;  // plain (меняется только из веб-UI), хэшируется отдельно позже
    int         web_port = 8080;

    // === Методы ===
    bool load(const std::string& db_path);
    bool save_all();

    // Отдельные операции, изменяют БД немедленно
    bool set_active(bool v);
    bool set_response_text(const std::string& t);
    bool set_test_dm_mode(bool v);
    bool set_test_dm_range(int64_t mn, int64_t mx);
    bool add_test_dm_user(int64_t uid);
    bool remove_test_dm_user(int64_t uid);

    bool upsert_rule(const ChatRule& r);
    bool remove_rule(int64_t chat_id);
    bool add_user_to_rule(int64_t chat_id, int64_t user_id);
    bool remove_user_from_rule(int64_t chat_id, int64_t user_id);
    bool update_range(int64_t chat_id, int64_t min_sum, int64_t max_sum);

    bool set_web_pass(const std::string& p);

    // Быстрая проверка (hot path): нужно ли реагировать на это сообщение?
    // возвращает pointer на правило или nullptr. lock-free после загрузки.
    const ChatRule* get_rule(int64_t chat_id) const;

    // Блокировка на запись (чтения в hot-path идут без лока — мы просто
    // меняем указатели атомарно при обновлении правил)
    std::mutex write_mutex;

private:
    sqlite3* db_ = nullptr;
    std::string db_path_;

    bool init_schema();
    bool load_from_db();
};

// Глобальный синглтон — у нас одно приложение, один конфиг.
Config& config();

} // namespace plusbot
