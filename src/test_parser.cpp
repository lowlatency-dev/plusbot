#include "sum_parser.h"
#include <cstdio>
#include <string>

using namespace plusbot;

static int fails = 0;

static void check(const std::string& input, int64_t expected) {
    auto r = parse_first_sum(input);
    int64_t got = r ? r->value : -1;
    const char* mark = (got == expected) ? "OK " : "FAIL";
    if (got != expected) ++fails;
    std::printf("%s  input=\"%s\"  expected=%ld  got=%ld\n",
                mark, input.c_str(), (long)expected, (long)got);
}

static void check_none(const std::string& input) {
    auto r = parse_first_sum(input);
    const char* mark = (!r) ? "OK " : "FAIL";
    if (r) ++fails;
    std::printf("%s  input=\"%s\"  expected=NONE  got=%ld\n",
                mark, input.c_str(), r ? (long)r->value : -1);
}

int main() {
    // Явные суффиксы
    check("50к",      50000);
    check("50 к",     50000);
    check("50k",      50000);
    check("50 k",     50000);
    check("50К",      50000);
    check("2кк",      2000000);
    check("2 млн",    2000000);
    check("2m",       2000000);

    // Разделители разрядов
    check("50000",    50000);
    check("50 000",   50000);
    check("50.000",   50000);
    check("50,000",   50000);
    check("1 000 000", 1000000);
    check("1,000,000", 1000000);

    // Неявные тысячи (правило рынка: < 1000 = тысячи)
    check("50 сбер",   50000);
    check("50 альфа",  50000);
    check("150 тинь",  150000);
    check("999 озон",  999000);

    // Граница: ровно 1000 и выше — не трогаем
    check("1000 сбер",  1000);
    check("1500 альфа", 1500);
    check("5000",       5000);

    // Сообщения с текстом вокруг
    check("ищу 50к альфа пж",     50000);
    check("надо 150 сбер срочно", 150000);
    check("кину 2кк на карту",    2000000);

    // Пустые / без чисел
    check_none("привет");
    check_none("");
    check_none("просто текст без цифр");

    // Не-разделитель
    // "50 abc" — первая группа 50, потом пробел + "abc" (не 3 цифры) → число = 50, <1000 → 50000
    check("50 abc",   50000);
    // "50.5" — первая группа 50, потом "." + "5" (не 3 цифры) → число = 50
    check("50.5",     50000);

    std::printf("\n=== %s: %d failures ===\n",
                fails == 0 ? "PASSED" : "FAILED", fails);
    return fails == 0 ? 0 : 1;
}
