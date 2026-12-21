#pragma once

#include "server/strategy_match.hpp"

#include <map>

namespace strategy {

class Lobbies {
public:
    static bool IsPacket(std::string_view bytes) { return bytes.substr(0, 3) == "4X|"; }
    std::string Receive(uint64_t peer, std::string_view bytes, uint64_t now);
    int Count() const;
    bool Contains(uint64_t peer) const;
    void Disconnect(uint64_t peer, uint64_t now);
    void Tick(uint64_t now);

private:
    std::map<uint32_t, Match> rooms_;
    uint32_t nextId_ = 1;
    std::mt19937 seeds_{std::random_device{}()};
    std::string List() const;
};

} // namespace strategy
