#include "server/pr7_room.hpp"
#include "security/secure_udp_socket.hpp"
#include "steam/pr7_steam.h"
#include "transport/clock.hpp"
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
volatile std::sig_atomic_t stopping = 0;
void Signal(int) { stopping = 1; }
const char* Env(const char* key, const char* fallback = "") {
    const char* value = std::getenv(key); return value ? value : fallback;
}
}
int main(int argc, char** argv) try {
    std::cout.setf(std::ios::unitbuf); std::cerr.setf(std::ios::unitbuf);
    if (argc != 2 || (std::string(argv[1]) != "ip" && std::string(argv[1]) != "steam"))
        throw std::runtime_error("Usage: pr7_server ip|steam");
    const bool steam = std::string(argv[1]) == "steam";
    struct SteamGuard { bool active = false; ~SteamGuard() { if (active) p7_shutdown(); } } guard;
    std::unique_ptr<SecureUdpSocket> udp;
    if (steam) {
        if (p7_init(1, Env("PROJECT_TAG", "team07"), Env("BUILD_ID", "pr7-v1"), Env("STEAM_GSLT")) != 1) {
            char text[1024]{}; p7_error(text, sizeof(text)); throw std::runtime_error(text);
        }
        guard.active = true;
    } else {
        udp = std::make_unique<SecureUdpSocket>();
        if (!udp->IsOpen() || !udp->Bind(54000)) throw std::runtime_error("UDP bind failed on 54000");
    }
    std::signal(SIGTERM, Signal); std::signal(SIGINT, Signal);
    Pr7Room room; uint32_t revision = 0; uint64_t next = 0;
    std::map<uint64_t, Endpoint> endpoints;
    std::map<uint64_t, uint64_t> seen;
    auto leave = [&](uint64_t id) {
        if (room.Leave(id))
            std::cout << "[LEAVE] peer=" << id << " remaining=" << room.Count() << '\n';
        seen.erase(id);
        auto endpoint = endpoints.find(id);
        if (endpoint != endpoints.end()) {
            udp->ForgetPeer(endpoint->second); endpoints.erase(endpoint);
        }
        if (steam) p7_players(room.Count());
        next = 0;
    };
    std::cout << "[READY] map=Grid6x6 profile=" << (steam ? "steam" : "ip") << '\n';
    while (!stopping) {
        // Локальный hook для аварийного exit42; по умолчанию выключен.
        if (std::string(Env("PR7_ENABLE_CRASH_TEST")) == "1" &&
            std::ifstream("/tmp/pr7-crash-request").good()) {
            std::remove("/tmp/pr7-crash-request"); std::_Exit(42);
        }
        if (steam) {
            p7_pump();
            if (p7_state() == 5) {
                char text[1024]{}; p7_error(text, sizeof(text)); throw std::runtime_error(text);
            }
            uint32_t closed; while (p7_closed(&closed)) leave(closed);
        }
        uint64_t now = NowUs();
        for (auto it = seen.begin(); it != seen.end();) {
            auto id = it->first; bool expired = now - it->second > 6'000'000; ++it;
            if (expired) {
                if (steam) p7_drop(static_cast<uint32_t>(id));
                leave(id);
            }
        }
        if (now >= next) {
            next = now + 100'000;
            if (revision == UINT32_MAX) throw std::runtime_error("snapshot revision exhausted; restart server");
            ++revision;
            for (const auto& item : seen) {
                int slot = room.Find(item.first); if (slot < 0) continue;
                auto packet = prediction::SerializeWorld(room.World(), static_cast<uint8_t>(slot),
                    revision, room.Processed(slot), room.Result(slot));
                if (steam) p7_send(static_cast<uint32_t>(item.first), packet.data(), static_cast<int>(packet.size()));
                else udp->SendTo(endpoints.at(item.first), packet);
            }
        }
        uint8_t data[1024]; uint64_t peer = 0; int size = 0; Endpoint from{};
        if (steam) {
            uint32_t handle = 0; size = p7_recv(&handle, data, sizeof(data)); peer = handle;
            if (size < 0) throw std::runtime_error("Steam receive failed");
            if (!size) { std::this_thread::sleep_for(std::chrono::milliseconds(5)); continue; }
        } else {
            auto n = udp->ReceiveFrom(data, sizeof(data), from, std::chrono::milliseconds(5));
            if (!n) continue;
            size = static_cast<int>(*n); peer = (uint64_t(from.address) << 16) | from.port;
        }
        // Управление сессией находится внутри защищённого транспорта.
        if (size == 5 && std::memcmp(data, "LEAVE", 5) == 0) {
            leave(peer); if (steam) p7_drop(static_cast<uint32_t>(peer)); continue;
        }
        if (size == 4 && std::memcmp(data, "BEAT", 4) == 0) {
            if (room.Find(peer) >= 0) seen[peer] = now;
            continue;
        }
        auto parsed = parsePacket(data, size); auto* packet = std::get_if<Packet>(&parsed);
        if (!packet) continue;
        if (packet->header.type == CommandType::HELLO && packet->header.payloadSize == 0 && !packet->header.requiresAck) {
            bool fresh = room.Find(peer) < 0;
            int slot = room.Join(peer);
            if (slot < 0) {
                if (steam) p7_drop(static_cast<uint32_t>(peer));
                else udp->ForgetPeer(from);
                continue;
            }
            seen[peer] = now;
            if (!steam) endpoints[peer] = from; else p7_players(room.Count());
            if (fresh) std::cout << "[JOIN] peer=" << peer << " player=" << slot << '\n';
            next = 0; continue;
        }
        if (room.Find(peer) < 0) continue;
        if (packet->header.type == CommandType::TURN_INPUT) {
            auto input = prediction::ParseInput(*packet); if (!input) continue;
            seen[peer] = now;
            if (room.Input(peer, *input)) {
                int slot = room.Find(peer);
                std::cout << "[INPUT] peer=" << peer << " id=" << input->id
                          << " result=" << int(room.Result(slot)) << '\n';
                next = 0;
            }
        }
    }
    std::cout << "[STOP] closing session and transports\n";
    return 0;
} catch (const std::exception& e) { std::cerr << "[FATAL] " << e.what() << '\n'; return 1; }
