// SITL — виртуальный дирижабль на хосте (скелет этапа 0).
//
// Запускает «борт»: физика + MAVLink-телеметрия по UDP — тот же протокол и
// та же топология, что у реального борта (ESP-мост -> Wi-Fi). Bridge/дашборд
// подключаются к этому endpoint'у так же, как к железу.
//
//   ./blimp_sim [--sysid N] [--port P] [--seconds S]
//
// См. the_blimp/backlog/software-plan.md.

#include <blimp/mavlink.h>

#include "physics/physics.hpp"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace {

struct Options {
    int sysid = 1;
    int port = 14550;      // UDP-порт телеметрии (дефолт pymavlink/QGC)
    double seconds = 0.0;  // 0 — работать бесконечно
};

Options parse_args(int argc, char **argv)
{
    Options opt;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        auto next = [&]() -> const char * {
            return (i + 1 < argc) ? argv[++i] : nullptr;
        };
        if (std::strcmp(a, "--sysid") == 0 && next()) {
            opt.sysid = std::atoi(argv[i]);
        } else if (std::strcmp(a, "--port") == 0 && next()) {
            opt.port = std::atoi(argv[i]);
        } else if (std::strcmp(a, "--seconds") == 0 && next()) {
            opt.seconds = std::atof(argv[i]);
        } else {
            std::printf("Usage: %s [--sysid N] [--port P] [--seconds S]\n", argv[0]);
            std::exit(1);
        }
    }
    return opt;
}

}  // namespace

int main(int argc, char **argv)
{
    const Options opt = parse_args(argc, argv);

    // UDP-endpoint телеметрии (в железе — Wi-Fi ESP-моста).
    const int sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        std::perror("socket");
        return 1;
    }
    sockaddr_in dst = {};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(static_cast<uint16_t>(opt.port));
    dst.sin_addr.s_addr = inet_addr("127.0.0.1");

    auto send_msg = [&](const mavlink_message_t &m) {
        uint8_t buf[MAVLINK_MAX_PACKET_LEN];
        const uint16_t n = mavlink_msg_to_send_buffer(buf, &m);
        ::sendto(sock, buf, n, 0, reinterpret_cast<const sockaddr *>(&dst), sizeof(dst));
    };

    blimp::sim::Physics physics;

    std::printf("blimp_sim: SysID=%d, telemetry udp://127.0.0.1:%d\n", opt.sysid, opt.port);

    using clock = std::chrono::steady_clock;
    const auto start = clock::now();
    auto last_tick = start;
    auto last_heartbeat = start - std::chrono::seconds(2);
    auto last_position = start;
    auto last_status = start;
    const auto tick_period = std::chrono::milliseconds(10);  // 100 Гц физики

    while (true) {
        const auto now = clock::now();
        const double elapsed = std::chrono::duration<double>(now - start).count();
        if (opt.seconds > 0 && elapsed >= opt.seconds) {
            break;
        }

        if (now - last_tick >= tick_period) {
            physics.step(std::chrono::duration<double>(now - last_tick).count());
            last_tick = now;
        }

        mavlink_message_t msg;

        if (now - last_heartbeat >= std::chrono::seconds(1)) {
            last_heartbeat = now;
            mavlink_msg_heartbeat_pack(opt.sysid, MAV_COMP_ID_AUTOPILOT1, &msg,
                                       MAV_TYPE_AIRSHIP, MAV_AUTOPILOT_INVALID,
                                       0, 0, MAV_STATE_STANDBY);
            send_msg(msg);
        }

        if (now - last_position >= std::chrono::milliseconds(100)) {
            last_position = now;
            const auto &s = physics.state();
            // TODO(этап 1): из ядра прошивки (estimator), конвертация в NED.
            mavlink_msg_local_position_ned_pack(
                opt.sysid, MAV_COMP_ID_AUTOPILOT1, &msg, 0,
                static_cast<float>(s.x_m), static_cast<float>(s.y_m),
                static_cast<float>(-s.z_m),  // TODO: оси зала -> NED
                static_cast<float>(s.vx_mps), static_cast<float>(s.vy_mps),
                static_cast<float>(-s.vz_mps));
            send_msg(msg);
        }

        if (now - last_status >= std::chrono::seconds(1)) {
            last_status = now;
            const auto &s = physics.state();
            std::printf("t=%5.1fs  pos=(%+.2f, %+.2f, %+.2f) m  yaw=%+.2f rad\n",
                        elapsed, s.x_m, s.y_m, s.z_m, s.yaw_rad);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    ::close(sock);
    std::printf("blimp_sim: done\n");
    return 0;
}
