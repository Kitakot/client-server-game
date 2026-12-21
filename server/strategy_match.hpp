#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace strategy {

constexpr int Players = 3;
constexpr int Neutral = Players;
constexpr int Rebels = Neutral + 1;
constexpr int Side = 7;
constexpr int Cells = Side * Side;
constexpr int MaxUnits = 9;
constexpr uint64_t PresenceSeconds = 12;

enum class Phase { Lobby, Turns, Congress, Finished };
enum class Relation { Peace, War, Alliance };

struct Tile {
    char terrain = 'p';
    int owner = -1;
    char building = '.';
    char work = '.';
    bool resource = false;
};

struct Unit {
    int owner = -1;
    int cell = 0;
    int hp = 0;
    int ap = 0;
    int level = 1;
};

struct Seat {
    uint64_t peer = 0;
    uint64_t seen = 0;
    uint32_t ack = 0;
    std::string_view result = "ok";
    int gold = 12;
    int science = 5;
    unsigned tech = 0;
    int built = 0;
    int kills = 0;
    int works = 0;
    int upgrades = 0;
    int vote = -1;
    bool forfeited = false;
    uint64_t chatAfter = 0;
};

class Match {
public:
    Match(uint32_t id, int map, int rules, uint32_t seed);
    uint32_t Id() const { return id_; }
    int Map() const { return map_; }
    int Rules() const { return rules_; }
    Phase Stage() const { return phase_; }
    int Count() const;
    int Find(uint64_t peer) const;
    int Join(uint64_t peer, uint64_t now);
    void Leave(int player, uint64_t now);
    void Tick(uint64_t now);
    void Touch(int player, uint64_t now) { seats_[player].seen = now; }
    void Act(int player, uint32_t seq, uint32_t turn, std::string_view action,
             const std::vector<int>& args, uint64_t now);
    void Say(int player, uint32_t seq, std::string_view hex, uint64_t now);
    std::string ReadChat(uint32_t after) const;
    std::string Snapshot(int player, uint64_t now) const;

private:
    uint32_t id_;
    int map_;
    int rules_;
    std::mt19937 rng_;
    Phase phase_ = Phase::Lobby;
    uint64_t revision_ = 1;
    uint32_t turn_ = 0;
    int round_ = 0;
    int active_ = -1;
    uint64_t deadline_ = 0;
    int proposal_ = 0;
    int policies_ = 0;
    int lastVote_ = -1;
    int event_ = 0;
    int festival_ = 0;
    int winner_ = -1;
    std::array<Tile, Cells> tiles_{};
    std::array<Unit, MaxUnits> units_{};
    std::array<Seat, Players> seats_{};
    std::array<std::array<Relation, Players + 1>, Players + 1> relations_{};
    std::array<std::array<int, Players>, Players> offers_{};

    struct Message {
        uint32_t id;
        int player;
        std::string hex;
    };
    std::deque<Message> chat_;
    uint32_t chatId_ = 0;

    void Start(uint64_t now);
    void RemovePlayer(int player);
    void AfterDeparture(uint64_t now);
    void BeginTurn(int player, uint64_t now);
    void Advance(uint64_t now);
    void ResolveCongress(uint64_t now);
    void BeginRound(uint64_t now);
    void Finish();
    void MapEvent();
    void NeutralAction();
    bool CongressComplete() const;
    void SetRelation(int one, int other, Relation value);
    bool Visible(int player, int cell) const;
    bool Nearby(int player, int cell) const;
    bool Hostile(int one, int other) const;
    int UnitAt(int cell) const;
    int Score(int player) const;
    std::array<int, Players> Rank() const;
    std::string_view Execute(int player, std::string_view action,
                             const std::vector<int>& args, uint64_t now);
};

} // namespace strategy
