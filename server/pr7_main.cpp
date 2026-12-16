#include "server/pr7_room.hpp"
#include "server/strategy_lobbies.hpp"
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
    // Docker читает pipe: C stdio не должен скрывать сообщения SDK до остановки.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::cout.setf(std::ios::unitbuf); std::cerr.setf(std::ios::unitbuf);
    const std::string_view profile = argc == 2 ? argv[1] : "";
    if (profile != "ip" && profile != "steam" && profile != "steam-4x")
        throw std::runtime_error("Usage: pr7_server ip|steam|steam-4x");
    const bool steam = profile != "ip";
    const bool steamStrategy = profile == "steam-4x";
    struct SteamGuard { bool active = false; ~SteamGuard() { if (active) p7_shutdown(); } } guard;
    std::unique_ptr<SecureUdpSocket> udp;
    if (steam) {
        if (p7_init(steamStrategy ? P7_STRATEGY_SERVER : P7_DEMO_SERVER, Env("PROJECT_TAG", "team07"),
                    Env("BUILD_ID", steamStrategy ? "pr7-4x-v1" : "pr7-v1"), Env("STEAM_GSLT")) != 1) {
            char text[1024]{}; p7_error(text, sizeof(text)); throw std::runtime_error(text);
        }
        guard.active = true;
    } else {
        udp = std::make_unique<SecureUdpSocket>();
        if (!udp->IsOpen() || !udp->Bind(54000)) throw std::runtime_error("UDP bind failed on 54000");
    }
    std::signal(SIGTERM, Signal); std::signal(SIGINT, Signal);
    Pr7Room room; uint32_t revision = 0; uint64_t next = 0;
    strategy::Lobbies lobbies;
    std::map<uint64_t, Endpoint> endpoints;
    std::map<uint64_t, uint64_t> seen;
    auto leave = [&](uint64_t id) {
        lobbies.Disconnect(id, NowUs() / 1'000'000);
        if (room.Leave(id))
            std::cout << "[LEAVE] peer=" << id << " remaining=" << room.Count() << '\n';
        seen.erase(id);
        auto endpoint = endpoints.find(id);
        if (endpoint != endpoints.end()) {
            udp->ForgetPeer(endpoint->second); endpoints.erase(endpoint);
        }
        if (steam && !steamStrategy) p7_players(room.Count());
        next = 0;
    };
    std::cout << "[READY] map=" << (steamStrategy ? "4X" : "Grid6x6") << " profile=" << profile << '\n';
    while (!stopping) {
        // Локальный hook для аварийного exit42; по умолчанию выключен.
        if (std::string(Env("PR7_ENABLE_CRASH_TEST")) == "1" &&
            std::ifstream("/tmp/pr7-crash-request").good()) {
            std::remove("/tmp/pr7-crash-request"); std::_Exit(42);
        }
        if (steam) {
            p7_pump();
            if (p7_state() == 5) {
                char text[1024]{}; p7_error(text, sizeof(text));
                // Печатаем до SteamGuard: очистка SDK тоже может заблокироваться.
                std::cerr << "[STEAM ERROR] " << text << '\n';
                throw std::runtime_error(text);
            }
            uint32_t closed; while (p7_closed(&closed)) leave(closed);
        }
        uint64_t now = NowUs();
        lobbies.Tick(now / 1'000'000);
        if (steamStrategy) p7_players(lobbies.Count());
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
        std::string_view message(reinterpret_cast<const char*>(data), static_cast<size_t>(size));
        if (strategy::Lobbies::IsPacket(message)) {
            std::string reply = (!steam || steamStrategy) && room.Find(peer) < 0
                ? lobbies.Receive(peer, message, NowUs() / 1'000'000)
                : "{\"type\":\"error\",\"code\":\"demo_session\"}";
            if (reply.size() > sizeof(data))
                reply = "{\"type\":\"error\",\"code\":\"response_limit\"}";
            if (steam)
                p7_send(static_cast<uint32_t>(peer), reinterpret_cast<const uint8_t*>(reply.data()),
                        static_cast<int>(reply.size()));
            else udp->SendTo(from, std::vector<uint8_t>(reply.begin(), reply.end()));
            continue;
        }
        // Управление сессией находится внутри защищённого транспорта.
        if (size == 5 && std::memcmp(data, "LEAVE", 5) == 0) {
            leave(peer);
            if (steam) p7_drop(static_cast<uint32_t>(peer));
            else udp->ForgetPeer(from);
            continue;
        }
        if (size == 4 && std::memcmp(data, "BEAT", 4) == 0) {
            if (room.Find(peer) >= 0) seen[peer] = now;
            continue;
        }
        auto parsed = parsePacket(data, size); auto* packet = std::get_if<Packet>(&parsed);
        if (!packet) continue;
        if (packet->header.type == CommandType::HELLO && packet->header.payloadSize == 0 && !packet->header.requiresAck) {
            if (steamStrategy || lobbies.Contains(peer)) continue;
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
