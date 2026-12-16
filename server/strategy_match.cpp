#include "server/strategy_match.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <sstream>

namespace strategy {
namespace {
constexpr int Capital[Players] = {0, 6, 45};
constexpr int Scout[Players] = {1, 5, 46};
constexpr int NeutralCity = 24;
constexpr int NeutralGuardCell = 31;
constexpr int NeutralGuardId = Players * 2;
constexpr unsigned Logistics = 1;
constexpr unsigned Engineering = 2;
constexpr unsigned Metallurgy = 4;
constexpr int TurnsSeconds = 20;
constexpr int VoteSeconds = 15;

int Distance(int a, int b) {
    return std::abs(a % Side - b % Side) + std::abs(a / Side - b / Side);
}
bool OnBoard(int cell) { return cell >= 0 && cell < Cells; }
int HexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

bool ValidChat(std::string_view hex) {
    if (hex.empty() || hex.size() > 240 || hex.size() % 2) return false;
    // Validate UTF-8 while reading the hex envelope, including scalar bounds.
    unsigned remaining = 0;
    int minimum = 0x80;
    int maximum = 0xbf;
    for (size_t i = 0; i < hex.size(); i += 2) {
        int high = HexValue(hex[i]);
        int low = HexValue(hex[i + 1]);
        if (high < 0 || low < 0) return false;
        int byte = high * 16 + low;
        if (remaining) {
            if (byte < minimum || byte > maximum) return false;
            --remaining;
            minimum = 0x80;
            maximum = 0xbf;
        } else if (byte >= 0xc2 && byte <= 0xdf) {
            remaining = 1;
        } else if (byte >= 0xe0 && byte <= 0xef) {
            remaining = 2;
            if (byte == 0xe0) minimum = 0xa0;
            if (byte == 0xed) maximum = 0x9f;
        } else if (byte >= 0xf0 && byte <= 0xf4) {
            remaining = 3;
            if (byte == 0xf0) minimum = 0x90;
            if (byte == 0xf4) maximum = 0x8f;
        } else if (byte >= 0x80) {
            return false;
        }
    }
    return remaining == 0;
}
}

Match::Match(uint32_t id, int map, int rules, uint32_t seed)
    : id_(id), map_(map), rules_(rules), rng_(seed) {
    for (auto& row : offers_) row.fill(-1);
}

int Match::Count() const {
    return static_cast<int>(std::count_if(seats_.begin(), seats_.end(),
        [](const Seat& seat) { return seat.peer != 0; }));
}

int Match::Find(uint64_t peer) const {
    for (int i = 0; i < Players; ++i)
        if (peer && seats_[i].peer == peer) return i;
    return -1;
}

int Match::Join(uint64_t peer, uint64_t now) {
    if (!peer || phase_ != Phase::Lobby) return -1;
    for (int i = 0; i < Players; ++i) {
        if (seats_[i].peer) continue;
        seats_[i] = Seat{};
        seats_[i].peer = peer;
        Touch(i, now);
        ++revision_;
        if (Count() == Players) Start(now);
        return i;
    }
    return -1;
}

void Match::Leave(int player, uint64_t now) {
    if (!seats_[player].peer) return;
    RemovePlayer(player);
    AfterDeparture(now);
}

void Match::RemovePlayer(int player) {
    seats_[player].peer = 0;
    ++revision_;
    if (phase_ == Phase::Lobby || phase_ == Phase::Finished) return;
    seats_[player].forfeited = true;
    for (Unit& unit : units_)
        if (unit.owner == player) unit.hp = 0;
    for (Tile& tile : tiles_) {
        if (tile.owner != player) continue;
        tile.owner = -1;
        tile.building = '.';
    }
    for (int other = 0; other <= Neutral; ++other) {
        SetRelation(player, other, Relation::Peace);
        if (other < Players) offers_[player][other] = offers_[other][player] = -1;
    }
}

void Match::AfterDeparture(uint64_t now) {
    if (phase_ == Phase::Lobby || phase_ == Phase::Finished) return;
    if (Count() <= 1) Finish();
    else if (phase_ == Phase::Turns && !seats_[active_].peer) Advance(now);
    else if (phase_ == Phase::Congress && CongressComplete()) ResolveCongress(now);
}

void Match::Tick(uint64_t now) {
    bool departed = false;
    for (int i = 0; i < Players; ++i) {
        if (!seats_[i].peer || now - seats_[i].seen < PresenceSeconds) continue;
        RemovePlayer(i);
        departed = true;
    }
    if (departed) AfterDeparture(now);
    if (now < deadline_) return;
    if (phase_ == Phase::Turns) Advance(now);
    if (phase_ == Phase::Congress && now >= deadline_) ResolveCongress(now);
}

bool Match::CongressComplete() const {
    return std::all_of(seats_.begin(), seats_.end(),
                       [](const Seat& seat) { return !seat.peer || seat.vote >= 0; });
}

void Match::Start(uint64_t now) {
    for (int cell : {7, 9, 15, 20, 29, 37, 40}) tiles_[cell].terrain = 'h';
    if (map_ == 1) {
        for (int cell : {22, 23, 25, 26, 27, 38}) tiles_[cell].terrain = 'w';
        for (int cell : {10, 30, 43}) tiles_[cell].terrain = 'h';
    }
    for (int p = 0; p < Players; ++p) {
        tiles_[Capital[p]].owner = p;
        tiles_[Capital[p]].building = 'c';
        tiles_[Scout[p]].owner = p;
        units_[p * 2] = {p, Capital[p], 10, 0, 1};
        units_[p * 2 + 1] = {p, Scout[p], 10, 0, 1};
    }
    tiles_[NeutralCity].owner = Neutral;
    tiles_[NeutralCity].building = 'c';
    units_[NeutralGuardId] = {Neutral, NeutralGuardCell, 10, 0, 1};
    round_ = 1;
    BeginTurn(0, now);
}

void Match::BeginTurn(int player, uint64_t now) {
    phase_ = Phase::Turns;
    ++revision_;
    ++turn_;
    active_ = player;
    deadline_ = now + TurnsSeconds;
    for (Unit& unit : units_) {
        if (unit.hp && unit.owner == player)
            unit.ap = 3 + ((seats_[player].tech & Logistics) != 0);
    }
}

void Match::Advance(uint64_t now) {
    for (int p = active_ + 1; p < Players; ++p) {
        if (seats_[p].peer) {
            BeginTurn(p, now);
            return;
        }
    }
    if (round_ == (rules_ == 0 ? 6 : 4)) {
        Finish();
    } else if (round_ % 2 == 0) {
        phase_ = Phase::Congress;
        active_ = -1;
        ++turn_;
        ++revision_;
        deadline_ = now + VoteSeconds;
        // The second congress in Standard offers the other resolution.
        proposal_ = round_ == 2 ? 1 + static_cast<int>(rng_() % 2) : 3 - proposal_;
        lastVote_ = -1;
        for (Seat& seat : seats_) seat.vote = -1;
    } else {
        BeginRound(now);
    }
}

void Match::ResolveCongress(uint64_t now) {
    int yes = 0;
    for (const Seat& seat : seats_) if (seat.peer && seat.vote == 1) ++yes;
    lastVote_ = yes * 2 > Count() ? 1 : 0;
    if (lastVote_) policies_ |= 1 << (proposal_ - 1);
    BeginRound(now);
}

void Match::BeginRound(uint64_t now) {
    ++round_;
    festival_ = 0;
    NeutralAction();
    MapEvent();
    for (int p = 0; p < Players; ++p) {
        if (!seats_[p].peer) continue;
        Seat& seat = seats_[p];
        seat.gold += 3 + festival_ + ((policies_ & 1) ? 2 : 0);
        seat.science += 2;
        if (relations_[p][Neutral] == Relation::Alliance) ++seat.gold;
        for (const Tile& tile : tiles_) {
            if (tile.owner != p) continue;
            if (tile.building == 'f') seat.gold += 2;
            if (tile.building == 'l') ++seat.science;
            if (tile.resource) ++seat.gold;
        }
    }
    for (int p = 0; p < Players; ++p) {
        if (seats_[p].peer) {
            BeginTurn(p, now);
            return;
        }
    }
    Finish();
}

void Match::MapEvent() {
    const unsigned roll = rng_() % 3;
    const int first = static_cast<int>(rng_() % Cells);
    // Events expose a public announcement; affected coordinates obey fog of war.
    event_ = 0;
    for (int i = 0; i < Cells; ++i) {
        const int cell = (first + i) % Cells;
        Tile& tile = tiles_[cell];
        if (roll == 0 && tile.terrain != 'w' && !tile.resource) {
            tile.resource = true;
            event_ = 1;
            return;
        }
        if (roll == 1 && (tile.building == 'f' || tile.building == 'l')) {
            tile.building = '.';
            event_ = 2;
            return;
        }
        if (roll == 2 && tile.owner == -1 && tile.terrain == 'h' && UnitAt(cell) < 0) {
            auto slot = std::find_if(units_.begin() + NeutralGuardId + 1, units_.end(),
                                     [](const Unit& unit) { return !unit.hp; });
            if (slot != units_.end()) {
                *slot = {Rebels, cell, 7, 0, 1};
                event_ = 3;
                return;
            }
        }
    }
    festival_ = 1;
    event_ = 4;
}

void Match::NeutralAction() {
    for (const Unit& guard : units_) {
        if (!guard.hp || guard.owner < Neutral) continue;
        for (Unit& unit : units_) {
            if (!unit.hp || unit.owner >= Neutral || Distance(guard.cell, unit.cell) != 1 ||
                !Hostile(guard.owner, unit.owner)) continue;
            unit.hp = std::max(0, unit.hp - 2);
            break;
        }
    }
}

void Match::Finish() {
    phase_ = Phase::Finished;
    active_ = -1;
    deadline_ = 0;
    ++revision_;
    for (int player : Rank()) {
        if (!seats_[player].forfeited) {
            winner_ = player;
            break;
        }
    }
}

void Match::SetRelation(int one, int other, Relation value) {
    relations_[one][other] = relations_[other][one] = value;
}

bool Match::Nearby(int player, int cell) const {
    return std::any_of(units_.begin(), units_.end(), [=](const Unit& unit) {
        return unit.hp && unit.owner == player && Distance(unit.cell, cell) <= 1;
    });
}

bool Match::Visible(int player, int cell) const {
    const int owner = tiles_[cell].owner;
    if (owner == player || (owner >= 0 && relations_[player][owner] == Relation::Alliance)) return true;
    for (const Unit& unit : units_) {
        if (unit.hp && Distance(unit.cell, cell) <= 2 &&
            (unit.owner == player ||
             (unit.owner <= Neutral && relations_[player][unit.owner] == Relation::Alliance))) return true;
    }
    return false;
}

bool Match::Hostile(int one, int other) const {
    if (one == Rebels || other == Rebels) return one != other;
    return relations_[one][other] == Relation::War;
}

int Match::UnitAt(int cell) const {
    for (int i = 0; i < MaxUnits; ++i)
        if (units_[i].hp && units_[i].cell == cell) return i;
    return -1;
}

int Match::Score(int player) const {
    const Seat& seat = seats_[player];
    int points = 3 * seat.built + 4 * seat.kills + 2 * seat.works + 2 * seat.upgrades;
    for (unsigned bit : {Logistics, Engineering, Metallurgy})
        if (seat.tech & bit) points += 5;
    for (const Tile& tile : tiles_) if (tile.owner == player) ++points;
    return points;
}

std::array<int, Players> Match::Rank() const {
    std::array<int, Players> ranked{0, 1, 2};
    std::sort(ranked.begin(), ranked.end(), [&](int a, int b) {
        if (seats_[a].forfeited != seats_[b].forfeited) return !seats_[a].forfeited;
        if (Score(a) != Score(b)) return Score(a) > Score(b);
        return a < b;
    });
    return ranked;
}

void Match::Act(int player, uint32_t seq, uint32_t turn, std::string_view action,
                const std::vector<int>& args, uint64_t now) {
    Seat& seat = seats_[player];
    if (seat.ack == std::numeric_limits<uint32_t>::max() || seq != seat.ack + 1) return;
    seat.ack = seq;
    ++revision_;
    if (turn != turn_) {
        seat.result = "stale_turn";
    } else if (phase_ == Phase::Congress && action == "VOTE") {
        if (args.size() != 1 || (args[0] != 0 && args[0] != 1)) seat.result = "bad_args";
        else if (seat.vote >= 0) seat.result = "already_voted";
        else {
            seat.vote = args[0];
            seat.result = "ok";
            if (CongressComplete()) ResolveCongress(now);
        }
    } else if (phase_ != Phase::Turns || active_ != player) {
        seat.result = "not_your_turn";
    } else {
        seat.result = Execute(player, action, args, now);
    }
}

std::string_view Match::Execute(int player, std::string_view action,
                               const std::vector<int>& args, uint64_t now) {
    Seat& seat = seats_[player];
    if (action == "END") {
        if (!args.empty()) return "bad_args";
        Advance(now);
        return "ok";
    }
    if (action == "RESEARCH") {
        if (args.size() != 1 || args[0] < 0 || args[0] > 2) return "bad_args";
        const unsigned bit = 1u << args[0];
        constexpr unsigned prerequisite[] = {0, Logistics, Engineering};
        constexpr int cost[] = {3, 5, 6};
        if (seat.tech & bit) return "already_researched";
        if ((seat.tech & prerequisite[args[0]]) != prerequisite[args[0]]) return "prerequisite";
        if (seat.science < cost[args[0]]) return "science";
        seat.science -= cost[args[0]];
        seat.tech |= bit;
        return "ok";
    }
    if (action == "DIPLO") {
        if (args.size() != 2 || args[0] < 0 || args[0] > Neutral || args[0] == player ||
            args[1] < 0 || args[1] > 2) return "bad_args";
        const int target = args[0];
        auto relation = static_cast<Relation>(args[1]);
        if (target == Neutral && tiles_[NeutralCity].owner != Neutral) return "neutral_defeated";
        if (relations_[player][target] == relation) return "same_relation";
        if (target == Neutral) {
            if (relation != Relation::War) {
                const int price = relation == Relation::Alliance ? 4 : 2;
                if (!Visible(player, NeutralCity)) return "hidden";
                if (seat.gold < price) return "gold";
                seat.gold -= price;
            }
            SetRelation(player, Neutral, relation);
        } else {
            if (!seats_[target].peer) return "no_player";
            if (relation == Relation::War || offers_[target][player] == args[1]) {
                SetRelation(player, target, relation);
                offers_[player][target] = offers_[target][player] = -1;
            } else {
                offers_[player][target] = args[1];
            }
        }
        return "ok";
    }
    if (action == "BUILD" || action == "TERRAIN") {
        if (args.size() != 2 || !OnBoard(args[0])) return "bad_args";
        const int cell = args[0];
        const int type = args[1];
        Tile& tile = tiles_[cell];
        if (!Visible(player, cell)) return "hidden";
        if (action == "BUILD") {
            if (type < 0 || type > 1) return "bad_args";
            if (tile.owner != player || tile.building != '.' || tile.terrain == 'w')
                return "bad_tile";
            const int cost = type == 0 ? 4 : 5;
            if (seat.gold < cost) return "gold";
            seat.gold -= cost;
            tile.building = type == 0 ? 'f' : 'l';
            ++seat.built;
            return "ok";
        }
        if (type < 0 || type > 2) return "bad_args";
        if (type != 0 && !(seat.tech & Engineering)) return "prerequisite";
        if (type == 1) {
            if (tile.terrain != 'w' || tile.work != '.' || tile.owner != -1 || !Nearby(player, cell))
                return "bad_tile";
        } else if (tile.owner != player || tile.terrain == 'w' ||
                   (type == 0 && tile.work != '.') || (type == 2 && tile.terrain != 'h')) {
            return "bad_tile";
        }
        constexpr int cost[] = {2, 4, 3};
        if (seat.gold < cost[type]) return "gold";
        seat.gold -= cost[type];
        if (type == 0) tile.work = 'r';
        if (type == 1) { tile.work = 'b'; tile.owner = player; }
        if (type == 2) tile.terrain = 'p';
        ++seat.works;
        return "ok";
    }
    if (action != "MOVE" && action != "ATTACK" && action != "UPGRADE") return "bad_action";
    if (args.size() != (action == "UPGRADE" ? 1u : 2u) || args[0] < 0 || args[0] >= MaxUnits)
        return "bad_args";
    Unit& unit = units_[args[0]];
    if (!unit.hp || unit.owner != player) return "bad_unit";
    if (action == "UPGRADE") {
        if (!(seat.tech & Metallurgy)) return "prerequisite";
        if (unit.level != 1) return "max_level";
        if (seat.gold < 5) return "gold";
        seat.gold -= 5;
        unit.level = 2;
        unit.hp += 3;
        ++seat.upgrades;
        return "ok";
    }
    const int cell = args[1];
    if (!OnBoard(cell) || Distance(unit.cell, cell) != 1) return "range";
    if (action == "MOVE") {
        Tile& tile = tiles_[cell];
        const int cost = tile.terrain == 'h' && tile.work != 'r' ? 2 : 1;
        if (unit.ap < cost) return "ap";
        if ((tile.terrain == 'w' && tile.work != 'b') || UnitAt(cell) >= 0 ||
            (tile.owner >= 0 && tile.owner != player && !Hostile(player, tile.owner) &&
             relations_[player][tile.owner] != Relation::Alliance)) return "blocked";
        const bool captureNeutral = tile.owner == Neutral && Hostile(player, Neutral);
        if (captureNeutral && units_[NeutralGuardId].hp) return "guarded";
        unit.ap -= cost;
        unit.cell = cell;
        if (tile.owner == -1 || Hostile(player, tile.owner)) tile.owner = player;
        if (captureNeutral)
            for (int p = 0; p < Players; ++p) SetRelation(p, Neutral, Relation::Peace);
        return "ok";
    }
    if (unit.ap < 2) return "ap";
    const int target = UnitAt(cell);
    if (target < 0 || !Hostile(player, units_[target].owner)) return "no_enemy";
    unit.ap -= 2;
    Unit& enemy = units_[target];
    const int cover = tiles_[cell].terrain == 'h' ? 1 : 0;
    const int treaty = (policies_ & 2) ? 1 : 0;
    enemy.hp = std::max(0, enemy.hp - (3 + unit.level - cover - treaty));
    if (!enemy.hp) ++seat.kills;
    return "ok";
}

void Match::Say(int player, uint32_t seq, std::string_view hex, uint64_t now) {
    Seat& seat = seats_[player];
    if (seat.ack == UINT32_MAX || seq != seat.ack + 1) return;
    seat.ack = seq;
    ++revision_;
    if (!ValidChat(hex)) {
        seat.result = "bad_chat";
        return;
    }
    if (now < seat.chatAfter || chatId_ == UINT32_MAX) {
        seat.result = "chat_limit";
        return;
    }
    seat.chatAfter = now + 1;
    chat_.push_back({++chatId_, player, std::string(hex)});
    if (chat_.size() > 16) chat_.pop_front();
    seat.result = "ok";
}

std::string Match::ReadChat(uint32_t after) const {
    for (const Message& entry : chat_) {
        if (entry.id <= after) continue;
        std::ostringstream out;
        out << "{\"type\":\"chat\",\"room\":" << id_ << ",\"id\":" << entry.id
            << ",\"from\":" << entry.player << ",\"hex\":\"" << entry.hex << "\"}";
        return out.str();
    }
    return "{\"type\":\"no_chat\"}";
}

std::string Match::Snapshot(int player, uint64_t now) const {
    const Seat& seat = seats_[player];
    std::ostringstream out;
    out << "{\"type\":\"state\",\"room\":" << id_ << ",\"rev\":" << revision_
        << ",\"map\":" << map_ << ",\"rules\":" << rules_ << ",\"phase\":" << static_cast<int>(phase_)
        << ",\"you\":" << player << ",\"turn\":" << turn_ << ",\"round\":" << round_
        << ",\"active\":" << active_ << ",\"left\":" << (deadline_ > now ? deadline_ - now : 0)
        << ",\"ack\":" << seat.ack << ",\"result\":\"" << seat.result << "\",\"gold\":" << seat.gold
        << ",\"science\":" << seat.science << ",\"tech\":" << seat.tech << ",\"event\":" << event_
        << ",\"proposal\":" << proposal_ << ",\"policies\":" << policies_ << ",\"vote\":" << seat.vote
        << ",\"lastVote\":" << lastVote_ << ",\"winner\":" << winner_ << ",\"chat\":" << chatId_
        << ",\"board\":\"";
    if (phase_ != Phase::Lobby) {
        for (int cell = 0; cell < Cells; ++cell) {
            if (!Visible(player, cell)) { out << "?????"; continue; }
            const Tile& tile = tiles_[cell];
            out << tile.terrain << (tile.owner < 0 ? '.' : char('0' + tile.owner))
                << tile.building << tile.work << (tile.resource ? '+' : '.');
        }
    }
    out << "\",\"units\":[";
    const char* comma = "";
    for (int id = 0; id < MaxUnits; ++id) {
        const Unit& unit = units_[id];
        if (!unit.hp || !Visible(player, unit.cell)) continue;
        out << comma << "[" << id << "," << unit.owner << "," << unit.cell << "," << unit.hp
            << "," << (unit.owner == player ? unit.ap : -1) << "," << unit.level << "]";
        comma = ",";
    }
    out << "],\"relations\":[";
    for (int p = 0; p <= Neutral; ++p)
        out << (p ? "," : "") << static_cast<int>(relations_[player][p]);
    out << "],\"offers\":[";
    for (int p = 0; p < Players; ++p) out << (p ? "," : "") << offers_[p][player];
    out << "],\"rank\":[";
    comma = "";
    for (int p : Rank()) {
        out << comma << "[" << p << "," << Score(p) << "," << (seats_[p].peer ? 1 : 0)
            << "," << (seats_[p].forfeited ? 1 : 0) << "]";
        comma = ",";
    }
    out << "],\"stats\":[";
    if (phase_ == Phase::Finished) {
        comma = "";
        for (int p = 0; p < Players; ++p) {
            const Seat& stats = seats_[p];
            out << comma << "[" << p << "," << stats.built << "," << stats.kills << ","
                << ((stats.tech & Logistics) != 0) + ((stats.tech & Engineering) != 0) +
                       ((stats.tech & Metallurgy) != 0)
                << "," << stats.works << "," << stats.upgrades << "]";
            comma = ",";
        }
    }
    out << "]}";
    return out.str();
}

} // namespace strategy
