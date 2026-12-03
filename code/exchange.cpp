#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Количество ПК в обмене: сервер (ID 0) и клиенты с ID от 1 до NODE_COUNT - 1.
// На всех ПК программа должна быть собрана с одинаковым значением.
constexpr int NODE_COUNT = 3;
static_assert(NODE_COUNT >= 2 && NODE_COUNT <= 256, "NODE_COUNT must be 2..256: node ID is sent in one byte");

using Clock = std::chrono::steady_clock;
void print_time(unsigned long long round, Clock::time_point start);

void check(int result, const char* operation) {
    if (result < 0) {
        std::perror(operation);
        std::exit(1);
    }
}
int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "Usage: ./isis_node <server|1..%d> <local-ip>\n", NODE_COUNT - 1);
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
    std::printf("Node %u joined, NODE_COUNT = %d\n", static_cast<unsigned>(id), NODE_COUNT);
    std::fflush(stdout);

    // Обмен идёт бесконечно, остановка - Ctrl+C.
    for (unsigned long long round = 1;; ++round) {
        // В пакет идёт только младший байт номера раунда. Узлы отстают друг от друга
        // не больше чем на раунд, поэтому его хватает, чтобы отличить текущий раунд от прошлого.
        const auto tag = static_cast<unsigned char>(round);
        const auto start = Clock::now();
        auto deadline = start + std::chrono::seconds(round == 1 && id != 0 ? 60 : 5);
        bool received[NODE_COUNT]{};
        for (int turn = 0; turn < NODE_COUNT; ++turn) {
            if (turn == id) {
                const unsigned char packet[] = {tag, id};
                check(sendto(fd, packet, sizeof(packet), 0,
                             reinterpret_cast<const sockaddr*>(&group), sizeof(group)), "sendto");
            } else {
                while (!received[turn]) {
                    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
                    pollfd event{fd, POLLIN, 0};
                    const int ready = ms > 0 ? poll(&event, 1, static_cast<int>(ms)) : 0;
                    check(ready, "poll");
                    if (ready == 0) {
                        std::fprintf(stderr, "Round %llu: timeout waiting for node %d\n", round, turn);
                        return 1;
                    }
                    unsigned char packet[2];
                    const int size = recvfrom(fd, packet, sizeof(packet), MSG_TRUNC, nullptr, nullptr);
                    check(size, "recvfrom");
                    if (size == 2 && packet[0] == tag && packet[1] < NODE_COUNT) {
                        received[packet[1]] = true;
                    }
                }
                if (turn == 0) deadline = Clock::now() + std::chrono::seconds(5);
            }
        }
        if (id == 0) print_time(round, start);
    }
}
