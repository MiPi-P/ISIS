#include <arpa/inet.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/socket.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "config.h"

// Настройки из isis.conf. Читаются один раз при запуске, во время обмена не меняются.
Config config;

// Пакет 1 КБ: номер раунда (8 байт, старший байт первым), ID отправителя (1 байт), остальное - нагрузка.
constexpr int PACKET_SIZE = 1024;

using Clock = std::chrono::steady_clock;

// timing.cpp: запись CSV, статистика и вывод в отдельном потоке. Времена в наносекундах, -1 - пакета не было.
bool csv_open(const char* path, int node_count, int limit_us, bool every_second);
void csv_push(unsigned long long round, long long exchange_ns, int lost, long long stall_ns,
              const long long* node_ns);
void csv_close();

// Ctrl+C не обрывает программу, а просит её завершиться: дописать CSV и вывести итоги.
volatile std::sig_atomic_t stop_requested = 0;
extern "C" void request_stop(int) { stop_requested = 1; }

long long to_ns(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(d).count();
}

// Раунд глазами этого узла.
struct Round {
    unsigned long long number = 0;          // 0 - клиент ещё не получил ни одного пакета
    Clock::time_point start;                // когда узел начал раунд
    Clock::time_point events[MAX_NODES];    // когда пришёл пакет узла (свой - когда отправлен)
    bool has[MAX_NODES] = {};               // пришёл ли пакет узла (свой - отправлен ли)
    int received = 0;                       // сколько пакетов других узлов пришло
    Clock::duration stall{};                // самая длинная остановка этой программы за раунд
};

void check(int result, const char* operation) {
    if (result < 0) {
        std::perror(operation);
        std::exit(1);
    }
}

// Ядро, которое скрипт run_rt.sh освободил для обмена. -1 - программа запущена без скрипта.
int dedicated_cpu() {
    const char* text = std::getenv("ISIS_CPU");
    if (text == nullptr) return -1;
    char* end = nullptr;
    const long cpu = std::strtol(text, &end, 10);
    return end != text && *end == '\0' && cpu >= 0 && cpu < CPU_SETSIZE ? static_cast<int>(cpu) : -1;
}

// Оставляет текущему потоку только ядро cpu или, наоборот, все ядра, кроме него. Новые потоки наследуют эту настройку.
int use_cpu(int cpu, bool only) {
    cpu_set_t cpus;
    if (sched_getaffinity(0, sizeof(cpus), &cpus) != 0) return -1;
    if (only) CPU_ZERO(&cpus);
    if (only) CPU_SET(cpu, &cpus);
    else CPU_CLR(cpu, &cpus);
    return sched_setaffinity(0, sizeof(cpus), &cpus);
}

// Учебная ошибка для разбора core-файла в gdb: запись за границу массива.
// В цикле нет проверки i < size, поэтому он идёт дальше по памяти, пока не дойдёт до страницы,
// которая программе не принадлежит. На ней ядро останавливает программу сигналом SIGSEGV.
// volatile не даёт компилятору выбросить эту запись при оптимизации.
[[gnu::noinline]] void crash_out_of_bounds() {
    const int size = 16;
    volatile int* buffer = new int[size];
    for (int i = 0;; ++i) buffer[i] = i;
}

void begin_round(Round& round, unsigned long long number) {
    round.number = number;
    round.received = 0;
    round.stall = {};
    std::fill_n(round.has, config.node_count, false);
    if (config.crash_round > 0 && number >= static_cast<unsigned long long>(config.crash_round)) {
        crash_out_of_bounds();
    }
    round.start = Clock::now();
}

void send_packet(int fd, const sockaddr_in& group, Round& round, unsigned char id) {
    unsigned char packet[PACKET_SIZE];
    for (int i = 0; i < 8; ++i) packet[i] = static_cast<unsigned char>(round.number >> (56 - 8 * i));
    packet[8] = id;
    check(static_cast<int>(sendto(fd, packet, sizeof(packet), 0,
                                  reinterpret_cast<const sockaddr*>(&group), sizeof(group))), "sendto");
    round.events[id] = Clock::now();
    round.has[id] = true;
}

// Прогрев перед обменом, иначе первый раунд заметно дольше остальных: процессор выходит на полную частоту,
// код отправки попадает в кэш, коммутатор запоминает адрес. Пакеты из одного байта остальные узлы
// отбрасывают по размеру.
void warm_up(int fd, const sockaddr_in& group) {
    const unsigned char packet = 0;
    for (int i = 0; i < 200; ++i) {
        check(static_cast<int>(sendto(fd, &packet, sizeof(packet), 0,
                                      reinterpret_cast<const sockaddr*>(&group), sizeof(group))), "sendto");
        const auto next = Clock::now() + std::chrono::milliseconds(1);
        while (Clock::now() < next) {}
    }
}

// Итог раунда: строка в очередь потоку записи. Никакого ввода-вывода здесь нет.
void finish_round(const Round& round, unsigned char id) {
    const int lost = config.node_count - 1 - round.received;
    // Начало отсчёта: на сервере - перед отправкой его пакета, на клиенте - первый пришедший пакет раунда.
    Clock::time_point origin = round.start;
    if (id != 0) {
        origin = Clock::time_point::max();
        for (int node = 0; node < config.node_count; ++node) {
            if (round.has[node] && round.events[node] < origin) origin = round.events[node];
        }
    }
    long long node_ns[MAX_NODES] = {};
    Clock::time_point end = origin;
    for (int node = 0; node < config.node_count; ++node) {
        node_ns[node] = round.has[node] ? to_ns(round.events[node] - origin) : -1;
        if (round.has[node]) end = std::max(end, round.events[node]);
    }
    const long long exchange_ns = lost == 0 ? to_ns(end - origin) : -1;  // время есть только у полного раунда
    csv_push(round.number, exchange_ns, lost, to_ns(round.stall), node_ns);
}

int main(int argc, char** argv) {
    // Без -c читается isis.conf из текущей папки, а если его нет, работают значения по умолчанию.
    const char* config_path = "isis.conf";
    const bool config_given = argc >= 3 && std::strcmp(argv[1], "-c") == 0;
    if (config_given) {
        config_path = argv[2];
        argc -= 2;
        argv += 2;
    }
    if (argc != 3 && argc != 4) {
        std::fprintf(stderr, "Usage: ./isis_node [-c config-file] <server|1|2|...> <local-ip> [csv-file]\n");
        return 1;
    }
    std::string error;
    errno = 0;
    if (load_config(config_path, config, error)) {
        std::printf("Config: %s\n", config_path);
    } else if (!config_given && errno == ENOENT) {
        std::printf("Config: %s not found, using defaults\n", config_path);
    } else {
        std::fprintf(stderr, "%s: %s\n", config_path, error.c_str());
        return 1;
    }
    unsigned char id = 0;
    if (std::strcmp(argv[1], "server") != 0) {
        char* end = nullptr;
        const long value = std::strtol(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || value < 0 || value >= config.node_count) {
            std::fprintf(stderr, "Expected server or a number from 0 to %d\n", config.node_count - 1);
            return 1;
        }
        id = static_cast<unsigned char>(value);
    }
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    check(fd, "socket");

    sockaddr_in group{};
    group.sin_family = AF_INET;
    group.sin_port = htons(static_cast<uint16_t>(config.port));
    inet_pton(AF_INET, config.group.c_str(), &group.sin_addr);

    ip_mreq membership{};
    membership.imr_multiaddr = group.sin_addr;
    if (inet_pton(AF_INET, argv[2], &membership.imr_interface) != 1) {
        std::fprintf(stderr, "Expected a local IPv4 address\n");
        return 1;
    }
    const int reuse = 1;
    check(setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)), "SO_REUSEADDR");
    check(bind(fd, reinterpret_cast<const sockaddr*>(&group), sizeof(group)), "bind");
    check(setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &membership.imr_interface,
                     sizeof(membership.imr_interface)), "IP_MULTICAST_IF");
    // Копия своего пакета нужна, только если другие узлы запущены на этом же ПК. В сети она лишь тратит время.
    check(setsockopt(fd, IPPROTO_IP, IP_MULTICAST_LOOP, &config.loopback, sizeof(config.loopback)),
          "IP_MULTICAST_LOOP");
    check(setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, sizeof(membership)), "IP_ADD_MEMBERSHIP");

    // По умолчанию времена пишутся в node<ID>.csv в текущей папке, другое имя - третьим аргументом.
    char default_csv[32];
    std::snprintf(default_csv, sizeof(default_csv), "node%u.csv", static_cast<unsigned>(id));
    const char* csv_path = argc == 4 ? argv[3] : default_csv;
    // Поток записи создаётся, пока выделенное ядро запрещено, и остаётся на остальных. Потом занимаем ядро сами.
    const int cpu = dedicated_cpu();
    if (cpu >= 0) use_cpu(cpu, false);
    if (!csv_open(csv_path, config.node_count, config.exchange_limit_us, id == 0)) {
        std::perror(csv_path);
        return 1;
    }
    if (cpu >= 0) check(use_cpu(cpu, true), "ISIS_CPU");
    const bool locked = mlockall(MCL_CURRENT) == 0;  // память программы не выгружается на диск
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    std::printf("Node %u joined, node_count = %d, group %s:%d, CSV: %s\n", static_cast<unsigned>(id),
                config.node_count, config.group.c_str(), config.port, csv_path);
    if (cpu >= 0) std::printf("Exchange on dedicated CPU %d, memory locked: %s\n", cpu, locked ? "yes" : "no");
    else std::printf("No dedicated CPU. For stable times start with sudo ./run_rt.sh\n");
    std::fflush(stdout);

    const auto loss_timeout = std::chrono::milliseconds(config.loss_timeout_ms);
    const auto silence_timeout = std::chrono::seconds(config.silence_timeout_s);
    const auto start_timeout = std::chrono::seconds(config.start_timeout_s);

    warm_up(fd, group);

    Round cur;  // текущий раунд
    const auto started = Clock::now();
    auto last_packet = started;  // когда пришёл последний нужный пакет
    auto last_loop = started;    // когда начался прошлый оборот цикла обмена

    // Завершить раунд и начать следующий. По истечении duration_s сервер новый раунд не начинает.
    auto next_round = [&] {
        finish_round(cur, id);
        if (id == 0 && config.duration_s > 0 && Clock::now() - started >= std::chrono::seconds(config.duration_s)) {
            stop_requested = 1;
            return;
        }
        begin_round(cur, cur.number + 1);
        last_loop = cur.start;
        if (id == 0) send_packet(fd, group, cur, id);
    };
    if (id == 0) {
        begin_round(cur, 1);
        send_packet(fd, group, cur, id);
    }

    // Обмен идёт до Ctrl+C или до конца duration_s. Пакеты ждём активно, без сна: процесс не тратит время на пробуждение,
    // зато занимает одно ядро на 100%. Потерянные пакеты обмен не останавливают.
    int exit_code = 0;
    unsigned char packet[PACKET_SIZE];
    while (!stop_requested) {
        // Оборот цикла занимает единицы микросекунд. Длинная пауза между оборотами значит,
        // что этот ПК отвлёкся и задержка возникла здесь, а не в сети.
        const auto now = Clock::now();
        cur.stall = std::max(cur.stall, now - last_loop);
        last_loop = now;

        // Раунд собран: свой пакет отправлен, пакеты всех остальных узлов пришли.
        if (cur.number != 0 && cur.has[id] && cur.received == config.node_count - 1) {
            next_round();
            continue;
        }

        const auto silence = cur.number == 0 ? start_timeout : silence_timeout;
        if (now >= (cur.number == 0 ? started : last_packet) + silence) {
            std::fprintf(stderr, "No packets for %lld s, stopping\n", static_cast<long long>(silence.count()));
            exit_code = 1;
            break;
        }
        // Недостающие пакеты не пришли за loss_timeout: сервер считает их потерянными и начинает следующий раунд.
        if (id == 0 && now >= std::max(cur.start, last_packet) + loss_timeout) {
            next_round();
            continue;
        }

        const auto size = recvfrom(fd, packet, sizeof(packet), MSG_DONTWAIT | MSG_TRUNC, nullptr, nullptr);
        if (size < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) continue;  // пакета пока нет
            std::perror("recvfrom");
            exit_code = 1;
            break;
        }
        const auto arrived = Clock::now();
        if (size != PACKET_SIZE) continue;
        unsigned long long number = 0;
        for (int i = 0; i < 8; ++i) number = (number << 8) | packet[i];
        const int from = packet[8];
        // Свой пакет (он возвращается через multicast loopback) и неизвестные ID пропускаем.
        if (from == id || from >= config.node_count) continue;
        if (cur.number == 0) begin_round(cur, number);  // клиент подключается к уже идущему обмену
        if (number < cur.number) continue;  // пакет прошлого раунда опоздал и уже учтён как потерянный
        if (number > cur.number) {
            if (id == 0) continue;  // клиенты не могут опередить сервер
            // Начался новый раунд, а текущий не собрался: недостающие пакеты потеряны.
            finish_round(cur, id);
            // Раунды, из которых до этого ПК не дошло ни одного пакета.
            for (unsigned long long skipped = cur.number + 1; skipped < number; ++skipped) {
                csv_push(skipped, -1, config.node_count - 1, -1, nullptr);
            }
            begin_round(cur, number);
        }
        if (cur.has[from]) continue;  // повтор
        cur.has[from] = true;
        cur.events[from] = arrived;
        ++cur.received;
        last_packet = arrived;
        // Клиент отправляет свой пакет, как только пришёл пакет узла с предыдущим ID.
        if (id != 0 && from == id - 1 && !cur.has[id]) send_packet(fd, group, cur, id);
    }

    csv_close();
    return exit_code;
}
