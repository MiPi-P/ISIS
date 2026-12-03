#include <chrono>
#include <cstdio>

void print_time(unsigned long long round, std::chrono::steady_clock::time_point start) {
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto us = std::chrono::duration<double, std::micro>(elapsed).count();
    std::printf("Round %llu: %.1f us\n", round, us);
    std::fflush(stdout);
}
