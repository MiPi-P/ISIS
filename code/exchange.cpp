#include <arpa/inet.h>
#include <sys/socket.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Количество ПК в обмене: сервер (ID 0) и клиенты с ID от 1 до NODE_COUNT - 1.
// На всех ПК программа должна быть собрана с одинаковым значением.
constexpr int NODE_COUNT = 3;
static_assert(NODE_COUNT >= 2 && NODE_COUNT <= 256, "NODE_COUNT must be 2..256: node ID is sent in one byte");

// Требование к времени обмена всех со всеми. Раунды дольше считаются в статистике отдельно.
constexpr auto EXCHANGE_LIMIT = std::chrono::microseconds(200);
// Сервер ждёт недостающие пакеты раунда столько времени после последнего пришедшего пакета,
// потом считает их потерянными и начинает следующий раунд.
constexpr auto LOSS_TIMEOUT = std::chrono::milliseconds(10);
// Если столько времени не приходит ни одного пакета, остальные ПК считаются остановленными.
constexpr auto SILENCE_TIMEOUT = std::chrono::seconds(5);
// Сколько клиент после запуска ждёт первый пакет.
constexpr auto START_TIMEOUT = std::chrono::seconds(60);

// Пакет: номер раунда (8 байт, старший байт первым) и ID отправителя.
constexpr int PACKET_SIZE = 9;

using Clock = std::chrono::steady_clock;

// timing.cpp: запись CSV в отдельном потоке. Времена в наносекундах, -1 - пакета не было.
bool csv_open(const char* path, int node_count);
void csv_push(unsigned long long round, long long exchange_ns, int lost, const long long* node_ns);
unsigned long long csv_close();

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
    Clock::time_point events[NODE_COUNT];   // когда пришёл пакет узла (свой - когда отправлен)
    bool has[NODE_COUNT] = {};              // пришёл ли пакет узла (свой - отправлен ли)
    int received = 0;                       // сколько пакетов других узлов пришло
};

// Статистика времени обмена по полным раундам и счётчик потерь.
struct Stats {
    unsigned long long rounds = 0;      // всего раундов
    unsigned long long complete = 0;    // раундов без потерь
    unsigned long long over_limit = 0;  // полных раундов дольше EXCHANGE_LIMIT
    unsigned long long lost = 0;        // потерянных пакетов
    long long min_ns = LLONG_MAX;
    long long max_ns = 0;
    double sum_ns = 0;

    void add(long long exchange_ns, int lost_packets) {
        ++rounds;
        lost += static_cast<unsigned long long>(lost_packets);
        if (exchange_ns < 0) return;
        ++complete;
        if (exchange_ns > to_ns(EXCHANGE_LIMIT)) ++over_limit;
        min_ns = std::min(min_ns, exchange_ns);
        max_ns = std::max(max_ns, exchange_ns);
        sum_ns += static_cast<double>(exchange_ns);
    }
    void print(const char* label) const {
        std::printf("%s: rounds %llu, exchange min/avg/max ", label, rounds);
        if (complete > 0) {
            std::printf("%.1f/%.1f/%.1f us", min_ns / 1000.0, sum_ns / static_cast<double>(complete) / 1000.0,
                        max_ns / 1000.0);
        } else {
            std::printf("-");
        }
        std::printf(", over %lld us: %llu, lost packets: %llu\n",
                    static_cast<long long>(EXCHANGE_LIMIT.count()), over_limit, lost);
        std::fflush(stdout);
    }
};

void check(int result, const char* operation) {
    if (result < 0) {
        std::perror(operation);
        std::exit(1);
    }
}

void begin_round(Round& round, unsigned long long number) {
    round = Round{};
    round.number = number;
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

// Итог раунда: строка в очередь записи CSV и статистика. Никакого ввода-вывода здесь нет.
void finish_round(const Round& round, unsigned char id, Stats& total, Stats& second) {
    const int lost = NODE_COUNT - 1 - round.received;
    // Начало отсчёта: на сервере - перед отправкой его пакета, на клиенте - первый пришедший пакет раунда.
    Clock::time_point origin = round.start;
    if (id != 0) {
        origin = Clock::time_point::max();
        for (int node = 0; node < NODE_COUNT; ++node) {
            if (round.has[node] && round.events[node] < origin) origin = round.events[node];
        }
    }
    long long node_ns[NODE_COUNT];
    Clock::time_point end = origin;
    for (int node = 0; node < NODE_COUNT; ++node) {
        node_ns[node] = round.has[node] ? to_ns(round.events[node] - origin) : -1;
        if (round.has[node]) end = std::max(end, round.events[node]);
    }
    const long long exchange_ns = lost == 0 ? to_ns(end - origin) : -1;  // время есть только у полного раунда
    csv_push(round.number, exchange_ns, lost, node_ns);
    total.add(exchange_ns, lost);
    second.add(exchange_ns, lost);
}

int main(int argc, char** argv) {
    if (argc != 3 && argc != 4) {
        std::fprintf(stderr, "Usage: ./isis_node <server|1..%d> <local-ip> [csv-file]\n", NODE_COUNT - 1);
        return 1;
    }
    unsigned char id = 0;
    if (std::strcmp(argv[1], "server") != 0) {
        char* end = nullptr;
        const long value = std::strtol(argv[1], &end, 10);
        if (end == argv[1] || *end != '\0' || value < 0 || value >= NODE_COUNT) {
            std::fprintf(stderr, "Expected server or a number from 0 to %d\n", NODE_COUNT - 1);
            return 1;
        }
        id = static_cast<unsigned char>(value);
    }
    const int fd = socket(AF_INET, SOCK_DGRAM, 0);
    check(fd, "socket");

    sockaddr_in group{};
    group.sin_family = AF_INET;
    group.sin_port = htons(5000);
    inet_pton(AF_INET, "239.10.0.1", &group.sin_addr);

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
    check(setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &membership, sizeof(membership)), "IP_ADD_MEMBERSHIP");

    // По умолчанию времена пишутся в node<ID>.csv в текущей папке, другое имя - третьим аргументом.
    char default_csv[32];
    std::snprintf(default_csv, sizeof(default_csv), "node%u.csv", static_cast<unsigned>(id));
    const char* csv_path = argc == 4 ? argv[3] : default_csv;
    if (!csv_open(csv_path, NODE_COUNT)) {
        std::perror(csv_path);
        return 1;
    }
    std::signal(SIGINT, request_stop);
    std::signal(SIGTERM, request_stop);
    std::printf("Node %u joined, NODE_COUNT = %d, CSV: %s\n", static_cast<unsigned>(id), NODE_COUNT, csv_path);
    std::fflush(stdout);

    Round cur;              // текущий раунд
    Stats total, second;    // за весь прогон и за последнюю секунду
    const auto started = Clock::now();
    auto last_packet = started;  // когда пришёл последний нужный пакет
    auto last_report = started;

    // Завершить раунд и начать следующий. Сервер раз в секунду печатает сводку -
    // между раундами, поэтому на измеренное время обмена это не влияет.
    auto next_round = [&] {
        finish_round(cur, id, total, second);
        if (id == 0 && Clock::now() - last_report >= std::chrono::seconds(1)) {
            second.print("1 s");
            second = Stats{};
            last_report = Clock::now();
        }
        begin_round(cur, cur.number + 1);
        if (id == 0) send_packet(fd, group, cur, id);
    };
    if (id == 0) {
        begin_round(cur, 1);
        send_packet(fd, group, cur, id);
    }

    // Обмен идёт до Ctrl+C. Пакеты ждём активно, без сна: процесс не тратит время на пробуждение,
    // зато занимает одно ядро на 100%. Потерянные пакеты обмен не останавливают.
    int exit_code = 0;
    unsigned char packet[PACKET_SIZE];
    while (!stop_requested) {
        // Раунд собран: свой пакет отправлен, пакеты всех остальных узлов пришли.
        if (cur.number != 0 && cur.has[id] && cur.received == NODE_COUNT - 1) {
            next_round();
            continue;
        }

        const auto now = Clock::now();
        const auto silence = cur.number == 0 ? START_TIMEOUT : SILENCE_TIMEOUT;
        if (now >= (cur.number == 0 ? started : last_packet) + silence) {
            std::fprintf(stderr, "No packets for %lld s, stopping\n", static_cast<long long>(silence.count()));
            exit_code = 1;
            break;
        }
        // Недостающие пакеты не пришли за LOSS_TIMEOUT: сервер считает их потерянными и начинает следующий раунд.
        if (id == 0 && now >= std::max(cur.start, last_packet) + LOSS_TIMEOUT) {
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
        if (from == id || from >= NODE_COUNT) continue;
        if (cur.number == 0) begin_round(cur, number);  // клиент подключается к уже идущему обмену
        if (number < cur.number) continue;  // пакет прошлого раунда опоздал и уже учтён как потерянный
        if (number > cur.number) {
            if (id == 0) continue;  // клиенты не могут опередить сервер
            // Начался новый раунд, а текущий не собрался: недостающие пакеты потеряны.
            finish_round(cur, id, total, second);
            // Раунды, из которых до этого ПК не дошло ни одного пакета.
            for (unsigned long long skipped = cur.number + 1; skipped < number; ++skipped) {
                csv_push(skipped, -1, NODE_COUNT - 1, nullptr);
                total.add(-1, NODE_COUNT - 1);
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

    total.print("Total");
    const unsigned long long dropped_rows = csv_close();
    if (dropped_rows > 0) std::fprintf(stderr, "CSV: %llu rows were not written\n", dropped_rows);
    return exit_code;
}
