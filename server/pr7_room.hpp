#pragma once

#include "server/prediction_match.hpp"
#include <array>
#include <optional>
#include <cstdint>

// Идентификатор транспорта не задаёт игрока: слот назначает сервер.
class Pr7Room {
    std::array<std::optional<uint64_t>, 2> peers_{};
    std::array<uint32_t, 2> processed_{};
    std::array<prediction::Result, 2> results_{};
    prediction::World world_;
public:
    int Find(uint64_t peer) const {
        for (int i = 0; i < 2; ++i)
            if (peers_[i] && *peers_[i] == peer) return i;
        return -1;
    }
    int Count() const { return int(peers_[0].has_value()) + int(peers_[1].has_value()); }
    int Join(uint64_t peer) {
        int existing = Find(peer);
        if (existing >= 0) return existing;
        for (int i = 0; i < 2; ++i) if (!peers_[i]) {
            peers_[i] = peer;
            processed_[i] = 0;
            results_[i] = prediction::Result::Accepted;
            if (Count() == 1) world_.activePlayer = static_cast<uint8_t>(i);
            return i;
        }
        return -1;
    }
    bool Leave(uint64_t peer) {
        int i = Find(peer);
        if (i < 0) return false;
        peers_[i].reset(); processed_[i] = 0;
        if (!Count()) { world_ = prediction::World{}; processed_ = {}; results_ = {}; }
        else if (world_.activePlayer == i) {
            world_.activePlayer = static_cast<uint8_t>(1 - i);
            ++world_.turn; world_.units[1 - i].ap = 3;
        }
        return true;
    }
    bool Input(uint64_t peer, const prediction::Input& input) {
        int i = Find(peer);
        if (i < 0 || processed_[i] == UINT32_MAX || input.id != processed_[i] + 1) return false;
        results_[i] = prediction::Apply(world_, static_cast<uint8_t>(i), input);
        // Если остался один игрок, пропускаем отсутствующего участника.
        if (results_[i] == prediction::Result::Accepted && !peers_[world_.activePlayer]) {
            world_.activePlayer = static_cast<uint8_t>(i);
            ++world_.turn; world_.units[i].ap = 3;
        }
        processed_[i] = input.id;
        return true;
    }
    const prediction::World& World() const { return world_; }
    uint32_t Processed(int i) const { return processed_.at(i); }
    prediction::Result Result(int i) const { return results_.at(i); }
};
