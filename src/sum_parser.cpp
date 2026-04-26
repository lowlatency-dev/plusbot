#include "sum_parser.h"

#include <cctype>
#include <cstring>

namespace plusbot {

// Кириллические "к", "К", "м" в UTF-8:
//   "к" = 0xD0 0xBA
//   "К" = 0xD0 0x9A
//   "м" = 0xD0 0xBC
//   "М" = 0xD0 0x9C
static bool starts_with_cyr_k(std::string_view s, size_t pos) {
    return pos + 1 < s.size() && (uint8_t)s[pos] == 0xD0 &&
           ((uint8_t)s[pos+1] == 0xBA || (uint8_t)s[pos+1] == 0x9A);
}
static bool starts_with_cyr_m(std::string_view s, size_t pos) {
    return pos + 1 < s.size() && (uint8_t)s[pos] == 0xD0 &&
           ((uint8_t)s[pos+1] == 0xBC || (uint8_t)s[pos+1] == 0x9C);
}

// Подсчитать длину непрерывной последовательности ASCII-цифр, начиная с pos.
static size_t count_digits(std::string_view s, size_t pos) {
    size_t n = 0;
    while (pos + n < s.size() && s[pos + n] >= '0' && s[pos + n] <= '9') ++n;
    return n;
}

// Попытка прочесть суффикс множителя. Возвращает множитель (1, 1000, 1000000),
// и через out_end — новую позицию после суффикса.
// Если суффикса нет — множитель 1 и had_suffix=false.
static int64_t try_read_suffix(std::string_view s, size_t pos,
                               size_t& out_end, bool& had_suffix) {
    had_suffix = false;
    out_end = pos;

    // Опциональный один пробел между числом и суффиксом
    size_t p = pos;
    if (p < s.size() && s[p] == ' ') ++p;

    if (p >= s.size()) return 1;

    // Латинские kk / mln / m
    char c = (char)std::tolower((unsigned char)s[p]);
    // Кириллические "кк" (bytes: D0 BA D0 BA)
    if (starts_with_cyr_k(s, p) && starts_with_cyr_k(s, p + 2)) {
        had_suffix = true; out_end = p + 4; return 1000000;
    }
    // Кириллические "млн" (М/м + Л/л + Н/н)
    if (starts_with_cyr_m(s, p)) {
        // проверим дальше "лн"
        size_t q = p + 2;
        if (q + 3 < s.size() &&
            (uint8_t)s[q] == 0xD0 && ((uint8_t)s[q+1] == 0xBB || (uint8_t)s[q+1] == 0x9B) &&
            (uint8_t)s[q+2] == 0xD0 && ((uint8_t)s[q+3] == 0xBD || (uint8_t)s[q+3] == 0x9D)) {
            had_suffix = true; out_end = q + 4; return 1000000;
        }
        // Одиночный "м" НЕ считаем как множитель (м = метр / сбер слишком двусмысленно)
    }
    // Одиночная кириллическая "к" / "К"
    if (starts_with_cyr_k(s, p)) {
        had_suffix = true; out_end = p + 2; return 1000;
    }
    // Латинские kk / k / mln / m
    if (c == 'k') {
        // "kk" → млн
        if (p + 1 < s.size() && std::tolower((unsigned char)s[p+1]) == 'k') {
            had_suffix = true; out_end = p + 2; return 1000000;
        }
        had_suffix = true; out_end = p + 1; return 1000;
    }
    if (c == 'm') {
        // "mln"
        if (p + 2 < s.size() &&
            std::tolower((unsigned char)s[p+1]) == 'l' &&
            std::tolower((unsigned char)s[p+2]) == 'n') {
            had_suffix = true; out_end = p + 3; return 1000000;
        }
        // одиночная "m" — тоже млн (англ. привычка)
        had_suffix = true; out_end = p + 1; return 1000000;
    }

    // Суффикса нет
    return 1;
}

// Читаем число с возможными разделителями разрядов.
// Возвращает true, если число успешно прочитано.
// out_value — значение, out_end — позиция после последней цифры.
static bool read_number(std::string_view s, size_t start,
                        int64_t& out_value, size_t& out_end) {
    size_t p = start;
    int64_t val = 0;

    // Первая группа цифр
    size_t first_len = count_digits(s, p);
    if (first_len == 0) return false;
    // Первая группа 1-3 цифры (нормальные числа) или сразу больше 3
    // (например "50000" - читается одним махом, без разделителей).
    // Мы читаем ВСЕ цифры подряд, затем смотрим разделитель.
    for (size_t i = 0; i < first_len; ++i) {
        val = val * 10 + (s[p + i] - '0');
    }
    p += first_len;

    // Теперь пробуем присоединять группы через разделитель.
    // Разделитель: пробел, точка, запятая. За ним должно быть ровно 3 цифры.
    // Разделитель валиден только если первая группа была 1-3 цифры.
    while (first_len <= 3 && p < s.size()) {
        char sep = s[p];
        if (sep != ' ' && sep != '.' && sep != ',') break;

        // За разделителем должно быть ровно 3 цифры, и после них — не цифра
        size_t gd = count_digits(s, p + 1);
        if (gd != 3) break;
        // За этими тремя цифрами не должно идти ещё цифр (иначе это не разряд)
        if (p + 1 + 3 < s.size() && s[p + 1 + 3] >= '0' && s[p + 1 + 3] <= '9') break;

        // Присоединяем группу
        val = val * 1000;
        for (size_t i = 0; i < 3; ++i) val += (s[p + 1 + i] - '0');
        p += 1 + 3;
        first_len = 3; // следующую группу тоже допускаем
    }

    out_value = val;
    out_end = p;
    return true;
}

std::optional<ParsedSum> parse_first_sum(std::string_view text,
                                         int64_t implicit_threshold) {
    // Ищем первую цифру
    size_t i = 0;
    while (i < text.size() && !(text[i] >= '0' && text[i] <= '9')) ++i;
    if (i >= text.size()) return std::nullopt;

    int64_t num = 0;
    size_t num_end = 0;
    if (!read_number(text, i, num, num_end)) return std::nullopt;

    // Суффикс
    bool had_sfx = false;
    size_t after = num_end;
    int64_t mul = try_read_suffix(text, num_end, after, had_sfx);

    int64_t result = num * mul;

    // Правило рынка: если явного суффикса не было И число само < threshold,
    // значит это неявные тысячи.
    if (!had_sfx && result < implicit_threshold) {
        result *= 1000;
    }

    ParsedSum ps;
    ps.value = result;
    ps.start = i;
    ps.end = after;
    ps.had_suffix = had_sfx;
    return ps;
}

} // namespace plusbot
