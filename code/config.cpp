#include "config.h"

#include <arpa/inet.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace {

// Файл настроек маленький. Всё, что больше, почти наверняка не он.
constexpr std::size_t MAX_CONFIG_SIZE = 64 * 1024;

struct NumberKey {
    std::string_view name;
    int Config::*field;
    int min;
    int max;
};
constexpr NumberKey NUMBER_KEYS[] = {
    {"node_count", &Config::node_count, 2, MAX_NODES},
    {"port", &Config::port, 1, 65535},
    {"exchange_limit_us", &Config::exchange_limit_us, 1, 1000000},
    {"loss_timeout_ms", &Config::loss_timeout_ms, 1, 500},
    {"silence_timeout_s", &Config::silence_timeout_s, 1, 3600},
    {"start_timeout_s", &Config::start_timeout_s, 1, 3600},
    {"duration_s", &Config::duration_s, 0, 86400},
    {"loopback", &Config::loopback, 0, 1},
    {"crash_round", &Config::crash_round, 0, 1000000000},
};
constexpr std::size_t NUMBER_KEY_COUNT = sizeof(NUMBER_KEYS) / sizeof(NUMBER_KEYS[0]);

std::string_view trim(std::string_view text) {
    const char* spaces = " \t\r";  // \r остаётся, если файл сохранён в Windows
    const std::size_t first = text.find_first_not_of(spaces);
    if (first == std::string_view::npos) return {};
    return text.substr(first, text.find_last_not_of(spaces) - first + 1);
}

// Только цифры и только в пределах min..max. Переполнения нет: выходим, как только число стало больше max.
bool parse_number(std::string_view text, int min, int max, int& result) {
    if (text.empty()) return false;
    long long value = 0;
    for (const char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
        if (value > max) return false;
    }
    if (value < min) return false;
    result = static_cast<int>(value);
    return true;
}

bool parse_group(std::string_view text, std::string& result) {
    // inet_pton читает строку до нулевого байта, поэтому посторонние символы отсекаем сами.
    if (text.find_first_not_of("0123456789.") != std::string_view::npos) return false;
    const std::string address(text);
    in_addr parsed{};
    if (inet_pton(AF_INET, address.c_str(), &parsed) != 1) return false;
    if ((ntohl(parsed.s_addr) >> 28) != 0xE) return false;  // multicast: 224.0.0.0 - 239.255.255.255
    result = address;
    return true;
}

// Кусок файла для сообщения об ошибке: без управляющих символов и не длиннее 40 байт.
std::string printable(std::string_view text) {
    std::string result(text.substr(0, 40));
    for (char& c : result) {
        if (c < ' ' || c > '~') c = '?';
    }
    return result;
}

}  // namespace

bool parse_config(const char* data, std::size_t size, Config& config, std::string& error) {
    std::string_view rest(data, size);
    if (rest.substr(0, 3) == "\xEF\xBB\xBF") rest.remove_prefix(3);  // метка UTF-8 из Блокнота

    Config parsed;
    bool seen[NUMBER_KEY_COUNT + 1] = {};  // последний элемент - для group
    for (int line_number = 1; !rest.empty(); ++line_number) {
        const std::size_t line_end = rest.find('\n');
        std::string_view line = rest.substr(0, line_end);
        rest.remove_prefix(line_end == std::string_view::npos ? rest.size() : line_end + 1);

        line = trim(line.substr(0, line.find('#')));
        if (line.empty()) continue;
        const std::string where = "line " + std::to_string(line_number) + ": ";
        const std::size_t equals = line.find('=');
        if (equals == std::string_view::npos) {
            error = where + "expected key = value, got '" + printable(line) + "'";
            return false;
        }
        const std::string_view key = trim(line.substr(0, equals));
        const std::string_view value = trim(line.substr(equals + 1));

        std::size_t index = 0;
        while (index < NUMBER_KEY_COUNT && NUMBER_KEYS[index].name != key) ++index;
        if (index == NUMBER_KEY_COUNT && key != "group") {
            error = where + "unknown key '" + printable(key) + "'";
            return false;
        }
        if (seen[index]) {
            error = where + "key '" + printable(key) + "' is repeated";
            return false;
        }
        seen[index] = true;

        if (index == NUMBER_KEY_COUNT) {
            if (!parse_group(value, parsed.group)) {
                error = where + "group must be a multicast address 224.0.0.0 - 239.255.255.255";
                return false;
            }
            continue;
        }
        const NumberKey& number = NUMBER_KEYS[index];
        if (!parse_number(value, number.min, number.max, parsed.*number.field)) {
            error = where + std::string(key) + " must be a number from " + std::to_string(number.min) + " to " +
                    std::to_string(number.max) + ", got '" + printable(value) + "'";
            return false;
        }
    }
    config = parsed;
    return true;
}

bool load_config(const char* path, Config& config, std::string& error) {
    std::FILE* file = std::fopen(path, "rb");
    if (file == nullptr) {
        error = std::strerror(errno);
        return false;
    }
    std::string text(MAX_CONFIG_SIZE + 1, '\0');
    const std::size_t size = std::fread(&text[0], 1, text.size(), file);
    const bool failed = std::ferror(file) != 0;
    const int read_errno = errno;
    std::fclose(file);
    if (failed) {
        error = std::strerror(read_errno);
        return false;
    }
    if (size > MAX_CONFIG_SIZE) {
        error = "file is larger than 64 KB";
        return false;
    }
    return parse_config(text.data(), size, config, error);
}
