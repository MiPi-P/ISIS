#include <arpa/inet.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using Clock = std::chrono::steady_clock;
void print_time(int round, Clock::time_point start);

void check(int result, const char* operation) {
    if (result < 0) {
        std::perror(operation);
        std::exit(1);
    }
}
int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "Usage: ./isis_node <server|1|2> <local-ip>\n");
        return 1;
    }
    unsigned char id = 0;
    if (std::strcmp(argv[1], "1") == 0) id = 1;
    else if (std::strcmp(argv[1], "2") == 0) id = 2;
    else if (std::strcmp(argv[1], "server") != 0 && std::strcmp(argv[1], "0") != 0) {
        std::fprintf(stderr, "Expected server, 1 or 2\n");
        return 1;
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
    std::printf("Node %u joined\n", static_cast<unsigned>(id));
    std::fflush(stdout);

    for (unsigned char round = 1; round <= 10; ++round) {
        const auto start = Clock::now();
        auto deadline = start + std::chrono::seconds(round == 1 && id != 0 ? 60 : 5);
        bool received[3]{};
        for (unsigned char turn = 0; turn < 3; ++turn) {
            if (turn == id) {
                const unsigned char packet[] = {round, id};
                check(sendto(fd, packet, sizeof(packet), 0,
                             reinterpret_cast<const sockaddr*>(&group), sizeof(group)), "sendto");
            } else {
                while (!received[turn]) {
                    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now()).count();
                    pollfd event{fd, POLLIN, 0};
                    const int ready = ms > 0 ? poll(&event, 1, static_cast<int>(ms)) : 0;
                    check(ready, "poll");
                    if (ready == 0) {
                        std::fprintf(stderr, "Round %u: timeout waiting for node %u\n",
                                     unsigned(round), unsigned(turn));
                        return 1;
                    }
                    unsigned char packet[2];
                    const int size = recvfrom(fd, packet, sizeof(packet), MSG_TRUNC, nullptr, nullptr);
                    check(size, "recvfrom");
                    if (size == 2 && packet[0] == round && packet[1] < 3) {
                        received[packet[1]] = true;
                    }
                }
                if (turn == 0) deadline = Clock::now() + std::chrono::seconds(5);
            }
        }
        if (id == 0) print_time(round, start);
    }
    close(fd);
}
