#include <chrono>
#include <cstdio>

using Clock = std::chrono::steady_clock;

// Разделитель столбцов CSV. Точка с запятой - чтобы русский Excel сразу разложил данные по столбцам.
constexpr char CSV_SEP = ';';

namespace {
long long to_ns(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(d).count();
}
}  // namespace

// Создаёт CSV-файл и записывает заголовок: round;exchange_ns;lost;node0_ns;node1_ns;...
std::FILE* open_csv(const char* path, int node_count) {
    std::FILE* csv = std::fopen(path, "w");
    if (csv == nullptr) return nullptr;
    std::fprintf(csv, "round%cexchange_ns%clost", CSV_SEP, CSV_SEP);
    for (int node = 0; node < node_count; ++node) std::fprintf(csv, "%cnode%d_ns", CSV_SEP, node);
    std::fputc('\n', csv);
    std::fflush(csv);
    return csv;
}

// Записывает строку раунда. events[k] - когда пришёл пакет узла k (свой - когда отправлен),
// has[k] - был ли он, lost - сколько пакетов других узлов не пришло. Времена пишутся в наносекундах
// от origin, пустая ячейка - пакета не было. Время обмена (от origin до последнего события) есть
// только у полного раунда, его функция и возвращает.
Clock::duration write_round(std::FILE* csv, unsigned long long round, int lost, Clock::time_point origin,
                            const Clock::time_point* events, const bool* has, int node_count) {
    Clock::time_point end = origin;
    for (int node = 0; node < node_count; ++node) {
        if (has[node] && events[node] > end) end = events[node];
    }
    std::fprintf(csv, "%llu%c", round, CSV_SEP);
    if (lost == 0) std::fprintf(csv, "%lld", to_ns(end - origin));
    std::fprintf(csv, "%c%d", CSV_SEP, lost);
    for (int node = 0; node < node_count; ++node) {
        std::fputc(CSV_SEP, csv);
        if (has[node]) std::fprintf(csv, "%lld", to_ns(events[node] - origin));
    }
    std::fputc('\n', csv);
    std::fflush(csv);  // строка сразу уходит в файл, поэтому при Ctrl+C завершённые раунды не теряются
    return lost == 0 ? end - origin : Clock::duration::zero();
}

// Строки раундов first..last, в которых до узла не дошло ни одного пакета.
void write_silent_rounds(std::FILE* csv, unsigned long long first, unsigned long long last, int node_count) {
    for (unsigned long long round = first; round <= last; ++round) {
        std::fprintf(csv, "%llu%c%c%d", round, CSV_SEP, CSV_SEP, node_count - 1);
        for (int node = 0; node < node_count; ++node) std::fputc(CSV_SEP, csv);
        std::fputc('\n', csv);
    }
    std::fflush(csv);
}

void print_round(unsigned long long round, int lost, Clock::duration exchange) {
    if (lost > 0) {
        std::printf("Round %llu: %d packet(s) lost\n", round, lost);
    } else {
        std::printf("Round %llu: %.1f us\n", round, std::chrono::duration<double, std::micro>(exchange).count());
    }
    std::fflush(stdout);
}
