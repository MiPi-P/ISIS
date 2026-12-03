// Запись CSV в отдельном потоке. Цикл обмена только кладёт числа в кольцевой буфер в памяти,
// а форматирование и запись на диск делает другой поток, поэтому обмен на них не тратит время.
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <thread>

// Разделитель столбцов CSV. Точка с запятой - чтобы русский Excel сразу разложил данные по столбцам.
constexpr char CSV_SEP = ';';
// Сколько строк может ждать записи в памяти.
constexpr std::size_t RING_ROWS = 1 << 16;

namespace {
std::FILE* csv = nullptr;
std::size_t stride = 0;      // чисел в строке: round, exchange_ns, lost, node0_ns, node1_ns, ...
long long* ring = nullptr;   // RING_ROWS строк по stride чисел
std::atomic<std::size_t> head{0};  // сколько строк положил цикл обмена
std::atomic<std::size_t> tail{0};  // сколько строк записал поток
std::atomic<bool> finishing{false};
unsigned long long overflow = 0;   // строки, для которых не хватило места в буфере
std::thread* writer = nullptr;

// Пустая ячейка вместо -1: пакета не было или раунд неполный.
void write_row(const long long* row) {
    std::fprintf(csv, "%lld%c", row[0], CSV_SEP);
    if (row[1] >= 0) std::fprintf(csv, "%lld", row[1]);
    std::fprintf(csv, "%c%lld", CSV_SEP, row[2]);
    for (std::size_t k = 3; k < stride; ++k) {
        std::fputc(CSV_SEP, csv);
        if (row[k] >= 0) std::fprintf(csv, "%lld", row[k]);
    }
    std::fputc('\n', csv);
}

void writer_loop() {
    for (;;) {
        const std::size_t from = tail.load(std::memory_order_relaxed);
        const std::size_t to = head.load(std::memory_order_acquire);
        if (from == to) {
            if (finishing.load(std::memory_order_acquire) && head.load(std::memory_order_acquire) == from) break;
            std::fflush(csv);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        for (std::size_t i = from; i != to; ++i) write_row(&ring[(i % RING_ROWS) * stride]);
        tail.store(to, std::memory_order_release);
    }
    std::fflush(csv);
}
}  // namespace

// Создаёт CSV-файл с заголовком round;exchange_ns;lost;node0_ns;... и запускает поток записи.
bool csv_open(const char* path, int node_count) {
    csv = std::fopen(path, "w");
    if (csv == nullptr) return false;
    std::setvbuf(csv, nullptr, _IOFBF, 1 << 20);
    std::fprintf(csv, "round%cexchange_ns%clost", CSV_SEP, CSV_SEP);
    for (int node = 0; node < node_count; ++node) std::fprintf(csv, "%cnode%d_ns", CSV_SEP, node);
    std::fputc('\n', csv);
    std::fflush(csv);
    stride = 3 + static_cast<std::size_t>(node_count);
    ring = new long long[RING_ROWS * stride]();  // память выделяется и заполняется заранее, до обмена
    writer = new std::thread(writer_loop);
    return true;
}

// Кладёт строку раунда в буфер. node_ns == nullptr - ни одного пакета.
void csv_push(unsigned long long round, long long exchange_ns, int lost, const long long* node_ns) {
    const std::size_t at = head.load(std::memory_order_relaxed);
    if (at - tail.load(std::memory_order_acquire) >= RING_ROWS) {
        ++overflow;
        return;
    }
    long long* row = &ring[(at % RING_ROWS) * stride];
    row[0] = static_cast<long long>(round);
    row[1] = exchange_ns;
    row[2] = lost;
    for (std::size_t k = 3; k < stride; ++k) row[k] = node_ns != nullptr ? node_ns[k - 3] : -1;
    head.store(at + 1, std::memory_order_release);
}

// Дописывает всё из буфера, закрывает файл. Возвращает число строк, не поместившихся в буфер.
unsigned long long csv_close() {
    finishing.store(true, std::memory_order_release);
    writer->join();
    std::fclose(csv);
    return overflow;
}
