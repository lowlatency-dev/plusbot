#include "filter.h"
#include "config.h"
#include "sum_parser.h"

namespace plusbot {

FilterDecision decide(int64_t chat_id,
                      int64_t user_id,
                      bool    is_private,
                      std::string_view text)
{
    FilterDecision d{false, 0, "unknown"};

    const Config& cfg = config();

    // 1) Глобальный тумблер
    if (!cfg.active.load(std::memory_order_relaxed)) {
        d.reason = "bot_off";
        return d;
    }

    // 2) Приватный чат (ЛС) — обрабатываем ТОЛЬКО если тест-режим включён
    //    и отправитель в списке test_dm_users.
    if (is_private) {
        if (!cfg.test_dm_mode.load(std::memory_order_relaxed)) {
            d.reason = "dm_mode_off";
            return d;
        }
        if (cfg.test_dm_users.find(user_id) == cfg.test_dm_users.end()) {
            d.reason = "dm_user_not_whitelisted";
            return d;
        }
        // В ЛС диапазон берём «любой», или из спец-правила? Для тестов — любой.
        // Парсим сумму, чтобы логически повторить то, что будет в группе.
        auto sum = parse_first_sum(text);
        if (!sum) { d.reason = "no_sum"; return d; }
        int64_t mn = cfg.test_dm_min.load(std::memory_order_relaxed);
        int64_t mx = cfg.test_dm_max.load(std::memory_order_relaxed);
        if (sum->value < mn) { d.reason = "dm_below_min"; d.matched_sum = sum->value; return d; }
        if (sum->value > mx) { d.reason = "dm_above_max"; d.matched_sum = sum->value; return d; }
        d.should_react = true;
        d.matched_sum  = sum->value;
        d.reason       = "dm_test_match";
        return d;
    }

    // 3) Группа — ищем правило чата
    const ChatRule* rule = cfg.get_rule(chat_id);
    if (!rule) { d.reason = "chat_not_watched"; return d; }

    // 4) Юзер должен быть в whitelist этого чата
    if (rule->user_ids.find(user_id) == rule->user_ids.end()) {
        d.reason = "user_not_watched";
        return d;
    }

    // 5) Парсим сумму
    auto sum = parse_first_sum(text);
    if (!sum) { d.reason = "no_sum"; return d; }

    // 6) Диапазон
    if (sum->value < rule->min_sum) { d.reason = "below_min"; d.matched_sum = sum->value; return d; }
    if (sum->value > rule->max_sum) { d.reason = "above_max"; d.matched_sum = sum->value; return d; }

    d.should_react = true;
    d.matched_sum  = sum->value;
    d.reason       = "match";
    return d;
}

} // namespace plusbot
