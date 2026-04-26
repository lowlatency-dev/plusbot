#include "config.h"

#include <cstdio>
#include <cstring>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace plusbot {

static const char* SCHEMA = R"SQL(
CREATE TABLE IF NOT EXISTS settings (
    key   TEXT PRIMARY KEY,
    value TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS rules (
    chat_id INTEGER PRIMARY KEY,
    title   TEXT NOT NULL DEFAULT '',
    min_sum INTEGER NOT NULL DEFAULT 0,
    max_sum INTEGER NOT NULL DEFAULT 1000000000
);

CREATE TABLE IF NOT EXISTS rule_users (
    chat_id INTEGER NOT NULL,
    user_id INTEGER NOT NULL,
    PRIMARY KEY (chat_id, user_id),
    FOREIGN KEY (chat_id) REFERENCES rules(chat_id) ON DELETE CASCADE
);

CREATE TABLE IF NOT EXISTS test_dm_users (
    user_id INTEGER PRIMARY KEY
);

PRAGMA foreign_keys = ON;
PRAGMA journal_mode = WAL;
PRAGMA synchronous  = NORMAL;
)SQL";

static Config g_config;
Config& config() { return g_config; }

static bool exec_sql(sqlite3* db, const std::string& sql, std::string* err = nullptr) {
    char* e = nullptr;
    if (sqlite3_exec(db, sql.c_str(), nullptr, nullptr, &e) != SQLITE_OK) {
        if (err) *err = e ? e : "";
        if (e) sqlite3_free(e);
        return false;
    }
    return true;
}

bool Config::init_schema() {
    std::string err;
    if (!exec_sql(db_, SCHEMA, &err)) {
        std::fprintf(stderr, "schema init failed: %s\n", err.c_str());
        return false;
    }
    return true;
}

bool Config::load_from_db() {
    std::lock_guard<std::mutex> g(write_mutex);

    // settings
    {
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(db_, "SELECT key, value FROM settings", -1, &st, nullptr);
        while (sqlite3_step(st) == SQLITE_ROW) {
            std::string k = (const char*)sqlite3_column_text(st, 0);
            std::string v = (const char*)sqlite3_column_text(st, 1);
            if      (k == "api_id")        api_id = std::atoi(v.c_str());
            else if (k == "api_hash")      api_hash = v;
            else if (k == "phone")         phone = v;
            else if (k == "active")        active.store(v == "1");
            else if (k == "response_text") response_text = v;
            else if (k == "test_dm_mode")  test_dm_mode.store(v == "1");
            else if (k == "test_dm_min")   test_dm_min.store(std::atoll(v.c_str()));
            else if (k == "test_dm_max")   test_dm_max.store(std::atoll(v.c_str()));
            else if (k == "web_user")      web_user = v;
            else if (k == "web_pass")      web_pass = v;
            else if (k == "web_port")      web_port = std::atoi(v.c_str());
        }
        sqlite3_finalize(st);
    }

    // rules
    rules.clear();
    {
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(db_, "SELECT chat_id, title, min_sum, max_sum FROM rules", -1, &st, nullptr);
        while (sqlite3_step(st) == SQLITE_ROW) {
            ChatRule r;
            r.chat_id = sqlite3_column_int64(st, 0);
            r.title   = (const char*)sqlite3_column_text(st, 1);
            r.min_sum = sqlite3_column_int64(st, 2);
            r.max_sum = sqlite3_column_int64(st, 3);
            rules[r.chat_id] = std::move(r);
        }
        sqlite3_finalize(st);
    }

    // rule_users
    {
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(db_, "SELECT chat_id, user_id FROM rule_users", -1, &st, nullptr);
        while (sqlite3_step(st) == SQLITE_ROW) {
            int64_t cid = sqlite3_column_int64(st, 0);
            int64_t uid = sqlite3_column_int64(st, 1);
            auto it = rules.find(cid);
            if (it != rules.end()) it->second.user_ids.insert(uid);
        }
        sqlite3_finalize(st);
    }

    // test_dm_users
    test_dm_users.clear();
    {
        sqlite3_stmt* st = nullptr;
        sqlite3_prepare_v2(db_, "SELECT user_id FROM test_dm_users", -1, &st, nullptr);
        while (sqlite3_step(st) == SQLITE_ROW) {
            test_dm_users.insert(sqlite3_column_int64(st, 0));
        }
        sqlite3_finalize(st);
    }

    return true;
}

bool Config::load(const std::string& db_path) {
    db_path_ = db_path;
    if (sqlite3_open(db_path.c_str(), &db_) != SQLITE_OK) {
        std::fprintf(stderr, "sqlite open failed: %s\n", sqlite3_errmsg(db_));
        return false;
    }
    if (!init_schema()) return false;
    return load_from_db();
}

static bool set_setting(sqlite3* db, const char* key, const std::string& value) {
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(db,
        "INSERT INTO settings(key,value) VALUES(?,?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
        -1, &st, nullptr) != SQLITE_OK) return false;
    sqlite3_bind_text(st, 1, key, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, value.c_str(), -1, SQLITE_TRANSIENT);
    bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

bool Config::save_all() {
    std::lock_guard<std::mutex> g(write_mutex);
    exec_sql(db_, "BEGIN");
    set_setting(db_, "api_id",        std::to_string(api_id));
    set_setting(db_, "api_hash",      api_hash);
    set_setting(db_, "phone",         phone);
    set_setting(db_, "active",        active.load() ? "1" : "0");
    set_setting(db_, "response_text", response_text);
    set_setting(db_, "test_dm_mode",  test_dm_mode.load() ? "1" : "0");
    set_setting(db_, "test_dm_min",   std::to_string(test_dm_min.load()));
    set_setting(db_, "test_dm_max",   std::to_string(test_dm_max.load()));
    set_setting(db_, "web_user",      web_user);
    set_setting(db_, "web_pass",      web_pass);
    set_setting(db_, "web_port",      std::to_string(web_port));
    exec_sql(db_, "COMMIT");
    return true;
}

bool Config::set_active(bool v) {
    active.store(v);
    std::lock_guard<std::mutex> g(write_mutex);
    return set_setting(db_, "active", v ? "1" : "0");
}

bool Config::set_response_text(const std::string& t) {
    std::lock_guard<std::mutex> g(write_mutex);
    response_text = t;
    return set_setting(db_, "response_text", t);
}

bool Config::set_test_dm_mode(bool v) {
    test_dm_mode.store(v);
    std::lock_guard<std::mutex> g(write_mutex);
    return set_setting(db_, "test_dm_mode", v ? "1" : "0");
}

bool Config::set_test_dm_range(int64_t mn, int64_t mx) {
    test_dm_min.store(mn);
    test_dm_max.store(mx);
    std::lock_guard<std::mutex> g(write_mutex);
    set_setting(db_, "test_dm_min", std::to_string(mn));
    set_setting(db_, "test_dm_max", std::to_string(mx));
    return true;
}

bool Config::add_test_dm_user(int64_t uid) {
    std::lock_guard<std::mutex> g(write_mutex);
    test_dm_users.insert(uid);
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db_, "INSERT OR IGNORE INTO test_dm_users(user_id) VALUES(?)", -1, &st, nullptr);
    sqlite3_bind_int64(st, 1, uid);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool Config::remove_test_dm_user(int64_t uid) {
    std::lock_guard<std::mutex> g(write_mutex);
    test_dm_users.erase(uid);
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db_, "DELETE FROM test_dm_users WHERE user_id=?", -1, &st, nullptr);
    sqlite3_bind_int64(st, 1, uid);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool Config::upsert_rule(const ChatRule& r) {
    std::lock_guard<std::mutex> g(write_mutex);
    rules[r.chat_id] = r;
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db_,
        "INSERT INTO rules(chat_id,title,min_sum,max_sum) VALUES(?,?,?,?) "
        "ON CONFLICT(chat_id) DO UPDATE SET title=excluded.title, min_sum=excluded.min_sum, max_sum=excluded.max_sum",
        -1, &st, nullptr);
    sqlite3_bind_int64(st, 1, r.chat_id);
    sqlite3_bind_text (st, 2, r.title.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 3, r.min_sum);
    sqlite3_bind_int64(st, 4, r.max_sum);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool Config::remove_rule(int64_t chat_id) {
    std::lock_guard<std::mutex> g(write_mutex);
    rules.erase(chat_id);
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db_, "DELETE FROM rules WHERE chat_id=?", -1, &st, nullptr);
    sqlite3_bind_int64(st, 1, chat_id);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool Config::add_user_to_rule(int64_t chat_id, int64_t user_id) {
    std::lock_guard<std::mutex> g(write_mutex);
    auto it = rules.find(chat_id);
    if (it == rules.end()) return false;
    it->second.user_ids.insert(user_id);
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db_, "INSERT OR IGNORE INTO rule_users(chat_id,user_id) VALUES(?,?)", -1, &st, nullptr);
    sqlite3_bind_int64(st, 1, chat_id);
    sqlite3_bind_int64(st, 2, user_id);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool Config::remove_user_from_rule(int64_t chat_id, int64_t user_id) {
    std::lock_guard<std::mutex> g(write_mutex);
    auto it = rules.find(chat_id);
    if (it != rules.end()) it->second.user_ids.erase(user_id);
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db_, "DELETE FROM rule_users WHERE chat_id=? AND user_id=?", -1, &st, nullptr);
    sqlite3_bind_int64(st, 1, chat_id);
    sqlite3_bind_int64(st, 2, user_id);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool Config::update_range(int64_t chat_id, int64_t min_sum, int64_t max_sum) {
    std::lock_guard<std::mutex> g(write_mutex);
    auto it = rules.find(chat_id);
    if (it == rules.end()) return false;
    it->second.min_sum = min_sum;
    it->second.max_sum = max_sum;
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db_, "UPDATE rules SET min_sum=?, max_sum=? WHERE chat_id=?", -1, &st, nullptr);
    sqlite3_bind_int64(st, 1, min_sum);
    sqlite3_bind_int64(st, 2, max_sum);
    sqlite3_bind_int64(st, 3, chat_id);
    bool ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

bool Config::set_web_pass(const std::string& p) {
    std::lock_guard<std::mutex> g(write_mutex);
    web_pass = p;
    return set_setting(db_, "web_pass", p);
}

const ChatRule* Config::get_rule(int64_t chat_id) const {
    auto it = rules.find(chat_id);
    return it == rules.end() ? nullptr : &it->second;
}

} // namespace plusbot
