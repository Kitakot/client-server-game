#pragma once

#include "security/game_security.h"
#include "transport/udp_socket.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <unordered_map>

class SecureUdpSocket {
    using Clock = std::chrono::steady_clock;

    struct Peer {
        std::unique_ptr<
            void,
            decltype(&sg_destroy)> ctx{
                nullptr,
                sg_destroy
            };

        Clock::time_point born = Clock::now();
    };

    UdpSocket wire;

    std::array<uint8_t, 32> identity{};

    std::unordered_map<uint64_t, Peer> peers;

    Clock::time_point logAt{};
    Clock::time_point rateAt = Clock::now();

    unsigned admissions = 0;

    static uint64_t Key(const Endpoint& endpoint) {
        return
            (uint64_t(endpoint.address) << 16) |
            endpoint.port;
    }

    void Cleanup() {
        auto now = Clock::now();

        for (
            auto it = peers.begin();
            it != peers.end();)
        {
            auto limit =
                sg_ready(it->second.ctx.get())
                    ? 600
                    : 10;

            if (
                now - it->second.born >=
                std::chrono::seconds(limit))
            {
                it = peers.erase(it);
            } else {
                ++it;
            }
        }
    }

    void Failure(const Endpoint& from) {
        auto now = Clock::now();

        // Не больше одной диагностической строки
        // в секунду на адаптер.
        if (now >= logAt) {
            std::cerr
                << "[AUTH_FAIL_OR_REPLAY] "
                << ToString(from)
                << '\n';

            logAt =
                now + std::chrono::seconds(1);
        }
    }

public:
<<<<<<< HEAD
=======
    // Удаляем криптосессию вместе с игровым endpoint: повторный вход создаёт новые ключи.
    void ForgetPeer(const Endpoint& endpoint) {
        peers.erase(Key(endpoint));
    }

>>>>>>> 49e4bbe2bca833baea09263bbf6d25c48ff6af94
    SecureUdpSocket() {
        const char* path =
            std::getenv("GAME_SERVER_KEY");

        if (!path) {
            throw std::runtime_error(
                "Set GAME_SERVER_KEY to private key file");
        }

        std::ifstream file(
            path,
            std::ios::binary);

        if (
            !file.read(
                reinterpret_cast<char*>(
                    identity.data()),
                identity.size()) ||
            file.peek() !=
                std::char_traits<char>::eof())
        {
            throw std::runtime_error(
                "Server key must contain exactly 32 bytes");
        }
    }

    ~SecureUdpSocket() {
        std::fill(
            identity.begin(),
            identity.end(),
            0);
    }

    bool IsOpen() const {
        return wire.IsOpen();
    }

    bool Bind(uint16_t port) {
        return wire.Bind(port);
    }

    bool SendTo(
        const Endpoint& to,
        const std::vector<uint8_t>& data)
    {
        auto it = peers.find(Key(to));

        if (it == peers.end()) {
            return false;
        }

        std::array<uint8_t, 1069> output{};

        int size = sg_seal(
            it->second.ctx.get(),
            data.data(),
            static_cast<int>(data.size()),
            output.data(),
            output.size());

        return
            size > 0 &&
            wire.SendTo(
                to,
                std::vector<uint8_t>(
                    output.begin(),
                    output.begin() + size));
    }

    std::optional<size_t> ReceiveFrom(
        uint8_t* buffer,
        size_t capacity,
        Endpoint& from,
        std::chrono::milliseconds timeout)
    {
        Cleanup();

        // Принимаем большую UDP-датаграмму целиком,
        // чтобы затем отклонить превышение лимита.
        std::array<uint8_t, 65536> raw{};

        auto received = wire.ReceiveFrom(
            raw.data(),
            raw.size(),
            from,
            timeout);

        if (
            !received ||
            *received < 5 ||
            *received > 1069)
        {
            return std::nullopt;
        }

        auto key = Key(from);
        auto it = peers.find(key);

        if (it == peers.end()) {
            const uint8_t hello[] = {
                'S', 'G', 1, 10, 1
            };

            if (
                *received != 69 ||
                !std::equal(
                    hello,
                    hello + 5,
                    raw.begin()))
            {
                return std::nullopt;
            }

            auto now = Clock::now();

            if (
                now - rateAt >=
                std::chrono::seconds(1))
            {
                rateAt = now;
                admissions = 0;
            }

            if (
                peers.size() >= 32 ||
                admissions >= 8)
            {
                return std::nullopt;
            }

            ++admissions;

            Peer peer;

            peer.ctx.reset(
                sg_create(
                    1,
                    identity.data()));

            if (!peer.ctx) {
                return std::nullopt;
            }

            it = peers.emplace(
                key,
                std::move(peer)).first;
        }

        std::array<uint8_t, 1069> output{};

        int action = 0;

        int size = sg_input(
            it->second.ctx.get(),
            raw.data(),
            static_cast<int>(*received),
            output.data(),
            output.size(),
            &action);

        if (size < 0) {
            Failure(from);
            return std::nullopt;
        }

        if (action == 1) {
            wire.SendTo(
                from,
                std::vector<uint8_t>(
                    output.begin(),
                    output.begin() + size));
        }

        if (
            action != 2 ||
            size <= 0 ||
            static_cast<size_t>(size) > capacity)
        {
            return std::nullopt;
        }

        std::copy_n(
            output.data(),
            size,
            buffer);

        return static_cast<size_t>(size);
    }
<<<<<<< HEAD
};
=======
};
>>>>>>> 49e4bbe2bca833baea09263bbf6d25c48ff6af94
