#include "server/strategy_lobbies.hpp"

#include <charconv>
#include <sstream>

namespace strategy {
namespace {
constexpr size_t MaxRooms = 8;

std::string Error(std::string_view reason) {
    return "{\"type\":\"error\",\"code\":\"" + std::string(reason) + "\"}";
}

std::string Left(uint32_t roomId) {
    return "{\"type\":\"left\",\"room\":" + std::to_string(roomId) + "}";
}

template<class T>
bool Number(std::string_view field, T& value) {
    if (field.empty()) return false;
    auto result = std::from_chars(field.data(), field.data() + field.size(), value);
    return result.ec == std::errc{} && result.ptr == field.data() + field.size();
}

std::vector<std::string_view> Split(std::string_view bytes) {
    std::vector<std::string_view> fields;
    while (fields.size() < 9) {
        const auto bar = bytes.find('|');
        fields.push_back(bytes.substr(0, bar));
        if (bar == std::string_view::npos) return fields;
        bytes.remove_prefix(bar + 1);
    }
    return {};
}
}

bool Lobbies::Contains(uint64_t peer) const {
    for (const auto& entry : rooms_)
        if (entry.second.Find(peer) >= 0) return true;
    return false;
}

int Lobbies::Count() const {
    int count = 0;
    for (const auto& entry : rooms_) count += entry.second.Count();
    return count;
}

void Lobbies::Disconnect(uint64_t peer, uint64_t now) {
    for (auto it = rooms_.begin(); it != rooms_.end(); ++it) {
        Match& room = it->second;
        int player = room.Find(peer);
        if (player < 0) continue;
        room.Leave(player, now);
        if (!room.Count()) rooms_.erase(it);
        return;
    }
}

void Lobbies::Tick(uint64_t now) {
    for (auto it = rooms_.begin(); it != rooms_.end();) {
        it->second.Tick(now);
        if (!it->second.Count()) it = rooms_.erase(it);
        else ++it;
    }
}

std::string Lobbies::List() const {
    std::ostringstream out;
    out << "{\"type\":\"lobbies\",\"rooms\":[";
    const char* comma = "";
    for (const auto& entry : rooms_) {
        const Match& room = entry.second;
        if (room.Stage() != Phase::Lobby) continue;
        out << comma << "[" << room.Id() << "," << room.Map() << "," << room.Rules()
            << "," << room.Count() << "," << Players << "]";
        comma = ",";
    }
    out << "]}";
    return out.str();
}

std::string Lobbies::Receive(uint64_t peer, std::string_view bytes, uint64_t now) {
    if (!peer || !IsPacket(bytes)) return Error("bad_packet");
    Tick(now);
    const auto fields = Split(bytes);
    if (fields.size() < 2) return Error("bad_packet");
    const auto verb = fields[1];
    if (verb == "LIST" && fields.size() == 2) return List();

    uint32_t roomId = 0;
    if (verb == "CREATE" && fields.size() == 5) {
        int map = -1, rules = -1, players = 0;
        if (!Number(fields[2], map) || !Number(fields[3], rules) || !Number(fields[4], players) ||
            map < 0 || map > 1 || rules < 0 || rules > 1 || players != Players)
            return Error("bad_config");
        for (auto& entry : rooms_) {
            Match& room = entry.second;
            const int player = room.Find(peer);
            if (player < 0) continue;
            room.Touch(player, now);
            return room.Snapshot(player, now);
        }
        if (rooms_.size() >= MaxRooms || nextId_ == UINT32_MAX) return Error("room_limit");
        roomId = nextId_++;
        auto& room = rooms_.try_emplace(roomId, roomId, map, rules, seeds_()).first->second;
        return room.Snapshot(room.Join(peer, now), now);
    }
    if (fields.size() < 3 || !Number(fields[2], roomId)) return Error("bad_packet");
    auto it = rooms_.find(roomId);
    if (verb == "LEAVE" && fields.size() == 3) {
        if (it != rooms_.end()) {
            Match& room = it->second;
            const int player = room.Find(peer);
            if (player >= 0) {
                room.Leave(player, now);
                if (!room.Count()) rooms_.erase(it);
            }
        }
        return Left(roomId);
    }
    if (it == rooms_.end()) return Error("no_room");
    Match& room = it->second;
    int player = room.Find(peer);

    if (verb == "JOIN" && fields.size() == 3 && player < 0) {
        if (Contains(peer)) return Error("already_joined");
        player = room.Join(peer, now);
        if (player < 0) return Error("room_closed");
    }
    if (player < 0) return Error("not_joined");
    if ((verb == "JOIN" || verb == "STATE") && fields.size() == 3) {
        room.Touch(player, now);
        return room.Snapshot(player, now);
    }
    if (verb == "CHAT" && fields.size() == 4) {
        uint32_t after = 0;
        if (!Number(fields[3], after)) return Error("bad_packet");
        room.Touch(player, now);
        return room.ReadChat(after);
    }
    uint32_t seq = 0;
    if (fields.size() < 5 || !Number(fields[3], seq) || !seq) return Error("bad_packet");
    if (verb == "SAY" && fields.size() == 5) {
        room.Touch(player, now);
        room.Say(player, seq, fields[4], now);
        return room.Snapshot(player, now);
    }
    uint32_t turn = 0;
    if (verb != "ACT" || fields.size() < 6 || !Number(fields[4], turn)) return Error("bad_packet");
    std::vector<int> args;
    for (size_t i = 6; i < fields.size(); ++i) {
        int value = 0;
        if (!Number(fields[i], value)) return Error("bad_packet");
        args.push_back(value);
    }
    room.Touch(player, now);
    room.Act(player, seq, turn, fields[5], args, now);
    return room.Snapshot(player, now);
}

} // namespace strategy
