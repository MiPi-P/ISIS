#pragma once

#include <cstddef>
#include <string>

// ID узла передаётся одним байтом, поэтому узлов не больше 256.
constexpr int MAX_NODES = 256;

// Настройки обмена. Здесь значения по умолчанию, в файле можно указать только те, что отличаются.
struct Config {
    int node_count = 3;                // сколько ПК в обмене вместе с сервером
    std::string group = "239.10.0.1";  // адрес группы multicast
    int port = 5000;                   // порт UDP
    int exchange_limit_us = 200;       // требование к времени обмена, раунды дольше считаются отдельно
    int loss_timeout_ms = 10;          // сколько сервер ждёт недостающие пакеты раунда
    int silence_timeout_s = 5;         // сколько ждать любой пакет, прежде чем завершиться
    int start_timeout_s = 60;          // сколько клиент после запуска ждёт первый пакет
    int duration_s = 0;                // сколько секунд идёт обмен, 0 - до Ctrl+C
    int loopback = 0;                  // 1 - все узлы запущены на одном ПК, проверка без сети
    int crash_round = 0;               // учебное падение на этом раунде, 0 - выключено
};

// Разбирает текст вида "ключ = значение". При ошибке возвращает false, пишет причину в error, а config не меняет.
bool parse_config(const char* data, std::size_t size, Config& config, std::string& error);

// Читает файл и разбирает его через parse_config.
bool load_config(const char* path, Config& config, std::string& error);
