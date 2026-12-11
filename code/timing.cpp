// Запись CSV, статистика и вывод на экран в отдельном потоке. Цикл обмена только кладёт числа
// в кольцевой буфер в памяти, поэтому ни диск, ни экран его не задерживают.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdio>
#include <thread>

// Разделитель столбцов CSV. Точка с запятой - чтобы русский Excel сразу разложил данные по столбцам.
constexpr char CSV_SEP = ';';
// Сколько строк может ждать записи в памяти: запас примерно на полминуты, если диск задумается.
constexpr std::size_t RING_ROWS = 1 << 19;
// Первые числа строки: round, exchange_ns, lost, stall_ns. Дальше идут node0_ns, node1_ns, ...
constexpr std::size_t FIXED_COLUMNS = 4;

using Clock = std::chrono::steady_clock;

namespace {

// Статистика времени обмена по полным раундам и счётчик потерь.
struct Stats {
    unsigned long long rounds = 0;      // всего раундов
    unsigned long long complete = 0;    // раундов без потерь
    unsigned long long over_limit = 0;  // полных раундов дольше требования
    unsigned long long lost = 0;        // потерянных пакетов
    long long min_ns = LLONG_MAX;
    long long max_ns = 0;
    double sum_ns = 0;
    long long max_stall_ns = 0;         // самая длинная остановка самой программы
};

std::FILE* csv = nullptr;
char file_buffer[1 << 20];
long long limit_ns = 0;
bool print_seconds = false;
std::size_t stride = 0;      // чисел в строке
long long* ring = nullptr;   // RING_ROWS строк по stride чисел
std::atomic<std::size_t> head{0};  // сколько строк положил цикл обмена
std::atomic<std::size_t> tail{0};  // сколько строк обработал поток
std::atomic<bool> finishing{false};
unsigned long long overflow = 0;   // строки, для которых не хватило места в буфере
Stats total;
std::thread* writer = nullptr;

void add(Stats& stats, const long long* row) {
    ++stats.rounds;
    stats.lost += static_cast<unsigned long long>(row[2]);
    stats.max_stall_ns = std::max(stats.max_stall_ns, row[3]);
    const long long exchange_ns = row[1];
    if (exchange_ns < 0) return;
    ++stats.complete;
    if (exchange_ns > limit_ns) ++stats.over_limit;
    stats.min_ns = std::min(stats.min_ns, exchange_ns);
    stats.max_ns = std::max(stats.max_ns, exchange_ns);
    stats.sum_ns += static_cast<double>(exchange_ns);
}

void print(const char* label, const Stats& stats) {
    std::printf("%s: rounds %llu, exchange min/avg/max ", label, stats.rounds);
    if (stats.complete > 0) {
        std::printf("%.1f/%.1f/%.1f us", stats.min_ns / 1000.0,
                    stats.sum_ns / static_cast<double>(stats.complete) / 1000.0, stats.max_ns / 1000.0);
    } else {
        std::printf("-");
    }
    std::printf(", over %lld us: %llu, lost packets: %llu, own pause max %.1f us\n", limit_ns / 1000,
                stats.over_limit, stats.lost, stats.max_stall_ns / 1000.0);
    std::fflush(stdout);
}

// Пустая ячейка вместо -1: пакета не было или раунд неполный.
void write_row(const long long* row) {
    std::fprintf(csv, "%lld", row[0]);
    for (std::size_t k = 1; k < stride; ++k) {
        std::fputc(CSV_SEP, csv);
        if (row[k] >= 0) std::fprintf(csv, "%lld", row[k]);
    }
    std::fputc('\n', csv);
}

void writer_loop() {
    Stats second;
    auto last_report = Clock::now();
    for (;;) {
        const bool last_pass = finishing.load(std::memory_order_acquire);
        const std::size_t from = tail.load(std::memory_order_relaxed);
        const std::size_t to = head.load(std::memory_order_acquire);
        for (std::size_t i = from; i != to; ++i) {
            const long long* row = &ring[(i % RING_ROWS) * stride];
            write_row(row);
            add(total, row);
            add(second, row);
        }
        tail.store(to, std::memory_order_release);
        if (last_pass) break;
        if (Clock::now() - last_report >= std::chrono::seconds(1)) {
            if (print_seconds && second.rounds > 0) print("1 s", second);
            second = Stats{};
            last_report = Clock::now();
            std::fflush(csv);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

}  // namespace

// Создаёт CSV-файл с заголовком и запускает поток записи. every_second - печатать сводку раз в секунду.
bool csv_open(const char* path, int node_count, int limit_us, bool every_second) {
    csv = std::fopen(path, "w");
    if (csv == nullptr) return false;
    std::setvbuf(csv, file_buffer, _IOFBF, sizeof(file_buffer));
    std::fprintf(csv, "round%cexchange_ns%clost%cstall_ns", CSV_SEP, CSV_SEP, CSV_SEP);
    for (int node = 0; node < node_count; ++node) std::fprintf(csv, "%cnode%d_ns", CSV_SEP, node);
    std::fputc('\n', csv);
    std::fflush(csv);
    limit_ns = limit_us * 1000LL;
    print_seconds = every_second;
    stride = FIXED_COLUMNS + static_cast<std::size_t>(node_count);
    ring = new long long[RING_ROWS * stride]();  // память выделяется и заполняется заранее, до обмена
    writer = new std::thread(writer_loop);
    return true;
}

// Кладёт строку раунда в буфер. node_ns == nullptr - не пришло ни одного пакета.
void csv_push(unsigned long long round, long long exchange_ns, int lost, long long stall_ns,
              const long long* node_ns) {
    const std::size_t at = head.load(std::memory_order_relaxed);
    if (at - tail.load(std::memory_order_acquire) >= RING_ROWS) {
        ++overflow;
        return;
    }
    long long* row = &ring[(at % RING_ROWS) * stride];
    row[0] = static_cast<long long>(round);
    row[1] = exchange_ns;
    row[2] = lost;
    row[3] = stall_ns;
    for (std::size_t k = FIXED_COLUMNS; k < stride; ++k) {
        row[k] = node_ns != nullptr ? node_ns[k - FIXED_COLUMNS] : -1;
    }
    head.store(at + 1, std::memory_order_release);
}

// Дописывает всё из буфера, закрывает файл и печатает итоги прогона.
void csv_close() {
    finishing.store(true, std::memory_order_release);
    writer->join();
    const bool written = std::fclose(csv) == 0;
    print("Total", total);
    const unsigned long long incomplete = total.rounds - total.complete;
    if (total.rounds == 0) {
        std::printf("Result: no rounds\n");
    } else if (total.over_limit == 0 && incomplete == 0) {
        std::printf("Result: all %llu rounds within %lld us, no lost packets\n", total.rounds, limit_ns / 1000);
    } else {
        std::printf("Result: of %llu rounds %llu slower than %lld us, %llu with lost packets\n", total.rounds,
                    total.over_limit, limit_ns / 1000, incomplete);
    }
    std::fflush(stdout);
    if (overflow > 0) std::fprintf(stderr, "CSV and statistics miss %llu rounds: buffer was full\n", overflow);
    if (!written) std::perror("CSV");
}
