// Фаззинг разбора isis.conf. libFuzzer вызывает LLVMFuzzerTestOneInput тысячи раз в секунду
// со случайно изменёнными данными. Ошибки памяти ловит AddressSanitizer, неопределённое поведение -
// UndefinedBehaviorSanitizer, а проверки ниже - ошибки в самой логике разбора.
#include <arpa/inet.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "../config.h"

#define REQUIRE(condition)                                          \
    do {                                                            \
        if (!(condition)) {                                         \
            std::fprintf(stderr, "Нарушено: %s\n", #condition);   \
            std::abort();                                           \
        }                                                           \
    } while (false)

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    Config config;
    config.node_count = 77;  // по этой метке видно, что при ошибке config не тронут
    std::string error;
    if (!parse_config(reinterpret_cast<const char*>(data), size, config, error)) {
        REQUIRE(!error.empty());
        REQUIRE(config.node_count == 77);
        for (const char c : error) REQUIRE(c >= ' ' && c <= '~');
        return 0;
    }
    // Разбор прошёл: любые принятые значения должны быть безопасны для программы обмена.
    REQUIRE(config.node_count >= 2 && config.node_count <= MAX_NODES);
    REQUIRE(config.port >= 1 && config.port <= 65535);
    REQUIRE(config.exchange_limit_us >= 1 && config.exchange_limit_us <= 1000000);
    REQUIRE(config.loss_timeout_ms >= 1 && config.loss_timeout_ms <= 500);
    REQUIRE(config.silence_timeout_s >= 1 && config.silence_timeout_s <= 3600);
    REQUIRE(config.start_timeout_s >= 1 && config.start_timeout_s <= 3600);
    REQUIRE(config.duration_s >= 0 && config.duration_s <= 86400);
    REQUIRE(config.loopback == 0 || config.loopback == 1);
    REQUIRE(config.crash_round >= 0 && config.crash_round <= 1000000000);
    in_addr address{};
    REQUIRE(config.group.find('\0') == std::string::npos);
    REQUIRE(inet_pton(AF_INET, config.group.c_str(), &address) == 1);
    REQUIRE((ntohl(address.s_addr) & 0xF0000000u) == 0xE0000000u);
    return 0;
}
