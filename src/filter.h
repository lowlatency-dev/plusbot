#pragma once

#include <string_view>
#include <cstdint>
#include <optional>

namespace plusbot {

// Решение фильтра
struct FilterDecision {
    bool    should_react;  // нужно ли отправлять "+"
    int64_t matched_sum;   // для логирования/UI (0 если не посчитана)
    const char* reason;    // причина отказа / "match" при успехе (для дебага)
};

// Главная функция hot path.
// Вызывается на каждое входящее сообщение.
//
// chat_id    — id чата, где сообщение
// user_id    — id отправителя
// is_private — приватный чат (ЛС) или группа
// text       — текст сообщения (валидный UTF-8)
FilterDecision decide(int64_t chat_id,
                      int64_t user_id,
                      bool    is_private,
                      std::string_view text);

} // namespace plusbot
