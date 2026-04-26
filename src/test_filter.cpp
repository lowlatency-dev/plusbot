#include "filter.h"
#include "config.h"
#include <cstdio>
#include <string>

using namespace plusbot;

static int fails = 0;

static void check(const char* name, bool got, bool expected,
                  int64_t got_sum = -1, int64_t exp_sum = -1) {
    bool ok = (got == expected) && (exp_sum < 0 || got_sum == exp_sum);
    if (!ok) ++fails;
    std::printf("%s  %s  react=%d(exp=%d)  sum=%ld(exp=%ld)\n",
                ok ? "OK " : "FAIL",
                name, got, expected, (long)got_sum, (long)exp_sum);
}

int main() {
    // Инициализация: создаём временную БД
    ::system("rm -f /tmp/plusbot_test.db");
    Config& c = config();
    if (!c.load("/tmp/plusbot_test.db")) {
        std::fprintf(stderr, "failed to load db\n");
        return 1;
    }

    // --- Сценарий: бот выключен ---
    c.set_active(false);
    {
        auto r = decide(-100, 123, false, "50к");
        check("[off] должен игнорить", r.should_react, false);
    }

    // --- Включаем ---
    c.set_active(true);

    // --- Сценарий: чат не под слежением ---
    {
        auto r = decide(-999, 123, false, "50к");
        check("[no_rule] чужой чат", r.should_react, false);
    }

    // --- Добавляем правило: чат -100, юзер 123, диапазон [10000, 100000] ---
    ChatRule rule;
    rule.chat_id = -100;
    rule.title   = "Test chat";
    rule.min_sum = 10000;
    rule.max_sum = 100000;
    rule.user_ids.insert(123);
    c.upsert_rule(rule);

    {
        auto r = decide(-100, 123, false, "50к");
        check("[match] 50к в [10к..100к]", r.should_react, true, r.matched_sum, 50000);
    }
    {
        auto r = decide(-100, 999, false, "50к");
        check("[wrong_user] не тот юзер", r.should_react, false);
    }
    {
        auto r = decide(-100, 123, false, "5к");
        check("[below_min] 5к<10к", r.should_react, false, r.matched_sum, 5000);
    }
    {
        auto r = decide(-100, 123, false, "150к");
        check("[above_max] 150к>100к", r.should_react, false, r.matched_sum, 150000);
    }
    {
        auto r = decide(-100, 123, false, "50 сбер");
        check("[implicit] 50 сбер = 50к", r.should_react, true, r.matched_sum, 50000);
    }
    {
        auto r = decide(-100, 123, false, "привет как дела");
        check("[no_sum] без чисел", r.should_react, false);
    }

    // --- Тест-режим ЛС ---
    c.set_test_dm_mode(false);
    {
        auto r = decide(555, 777, true, "50к");
        check("[dm_off] ЛС при выкл режиме", r.should_react, false);
    }
    c.set_test_dm_mode(true);
    {
        auto r = decide(555, 777, true, "50к");
        check("[dm_no_user] юзер не в списке DM", r.should_react, false);
    }
    c.add_test_dm_user(777);
    {
        auto r = decide(555, 777, true, "50к");
        check("[dm_match] друг в ЛС прислал 50к", r.should_react, true, r.matched_sum, 50000);
    }

    std::printf("\n=== %s: %d failures ===\n",
                fails == 0 ? "PASSED" : "FAILED", fails);
    return fails == 0 ? 0 : 1;
}
