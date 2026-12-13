#include "steam/pr7_steam.h"
#include <steam/steam_api.h>
#include <steam/steam_gameserver.h>
#include <steam/isteamnetworkingsockets.h>
#include <steam/isteamnetworkingutils.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <deque>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
struct Row { uint64_t id; std::string name, map; int players, max; };
std::string error;
bool initialized = false, serverMode = false;
void Check(bool ok, const char* text) { if (!ok) throw std::runtime_error(text); }
int Text(const std::string& s, char* out, int cap) {
    if (!out || cap <= 0 || s.size() >= static_cast<size_t>(cap)) return -1;
    std::memcpy(out, s.c_str(), s.size() + 1); return static_cast<int>(s.size());
}
std::string Clean(std::string s) {
    for (char& c : s) if (c == '|' || c == '\n' || c == '\r') c = ' ';
    return s;
}
template<class F> bool InitServer(F f) {
    if constexpr (std::is_invocable_v<F, uint32, uint16, uint16, EServerMode, const char*>)
        return f(0, 54000, 27016, eServerModeAuthentication, "1.0.0.0");
    else return f(0, 8766, 54000, 27016, eServerModeAuthentication, "1.0.0.0");
}
template<class T> auto Advertise(T* s, bool on, int)
    -> decltype(s->SetAdvertiseServerActive(on), void()) { s->SetAdvertiseServerActive(on); }
template<class T> auto Advertise(T* s, bool on, long)
    -> decltype(s->EnableHeartbeats(on), void()) { s->EnableHeartbeats(on); }
struct Runtime : ISteamMatchmakingServerListResponse {
    bool server, published = false, finished = false, loggedOn = false;
    int state = 0, players = 0;
    std::string project, build, expectedTags;
    Clock::time_point deadline = Clock::now() + std::chrono::seconds(60);
    ISteamNetworkingSockets* net = nullptr;
    HSteamListenSocket listen = k_HSteamListenSocket_Invalid;
    HSteamNetPollGroup group = k_HSteamNetPollGroup_Invalid;
    HSteamNetConnection connection = k_HSteamNetConnection_Invalid;
    HServerListRequest query = nullptr;
    std::vector<Row> rows;
    std::set<HSteamNetConnection> peers;
    std::deque<uint32_t> closed;
    CCallbackManual<Runtime, SteamNetConnectionStatusChangedCallback_t> clientNet;
    CCallbackManual<Runtime, SteamNetConnectionStatusChangedCallback_t, true> serverNet;
    CCallbackManual<Runtime, SteamServersConnected_t, true> login;
    CCallbackManual<Runtime, SteamServerConnectFailure_t, true> loginFailure;
    CCallbackManual<Runtime, SteamServersDisconnected_t, true> disconnected;
    Runtime(bool s, std::string p, std::string b) : server(s), project(p), build(b) {
        expectedTags = project + "," + build + ",";
        net = server ? SteamGameServerNetworkingSockets() : SteamNetworkingSockets();
        Check(net != nullptr, "Steam Networking Sockets unavailable");
        group = net->CreatePollGroup();
        Check(group != k_HSteamNetPollGroup_Invalid, "poll group failed");
        if (server) {
            serverNet.Register(this, &Runtime::Net);
            login.Register(this, &Runtime::LoggedOn);
            loginFailure.Register(this, &Runtime::LoginFailed);
            disconnected.Register(this, &Runtime::Disconnected);
        } else clientNet.Register(this, &Runtime::Net);
    }
    void LoggedOn(SteamServersConnected_t*) { loggedOn = true; }
    void LoginFailed(SteamServerConnectFailure_t* e) {
        error = "Steam login failed, EResult=" + std::to_string(int(e->m_eResult)); state = 5;
    }
    void Disconnected(SteamServersDisconnected_t* e) {
        loggedOn = false;
        error = "Steam backend disconnected, EResult=" + std::to_string(int(e->m_eResult)); state = 5;
    }
    void CancelSearch() {
        if (query) {
            SteamMatchmakingServers()->CancelQuery(query);
            SteamMatchmakingServers()->ReleaseRequest(query);
            query = nullptr;
        }
        finished = false;
    }
    void Drop(HSteamNetConnection h) {
        if (peers.erase(h)) closed.push_back(h);
        net->CloseConnection(h, 0, "leave", false);
        if (connection == h) connection = k_HSteamNetConnection_Invalid;
    }
    void Leave() {
        if (!server) CancelSearch();
        auto copy = peers; for (auto h : copy) Drop(h);
        if (connection != k_HSteamNetConnection_Invalid) Drop(connection);
        rows.clear(); if (!server) state = 0;
    }
    ~Runtime() {
        Leave(); clientNet.Unregister(); serverNet.Unregister();
        login.Unregister(); loginFailure.Unregister(); disconnected.Unregister();
        if (listen != k_HSteamListenSocket_Invalid) net->CloseListenSocket(listen);
        if (group != k_HSteamNetPollGroup_Invalid) net->DestroyPollGroup(group);
    }
    void Net(SteamNetConnectionStatusChangedCallback_t* e) {
        auto h = e->m_hConn; auto s = e->m_info.m_eState;
        if (server && s == k_ESteamNetworkingConnectionState_Connecting) {
            if (!published || peers.size() >= 2 || e->m_info.m_hListenSocket != listen) {
                net->CloseConnection(h, 0, "server full/not ready", false); return;
            }
            if (net->AcceptConnection(h) != k_EResultOK || !net->SetConnectionPollGroup(h, group)) {
                net->CloseConnection(h, 0, "accept failed", false); return;
            }
            peers.insert(h);
        }
        if (!server && h != connection) return;
        if (s == k_ESteamNetworkingConnectionState_Connected) {
            if (!server) { peers.insert(h); state = 4; }
            char text[8192]{};
            if (net->GetDetailedConnectionStatus(h, text, sizeof(text)) == 0)
                std::fprintf(stdout, "[STEAM ROUTE] %s\n", text);
        }
        if (s == k_ESteamNetworkingConnectionState_ClosedByPeer ||
            s == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
            error = e->m_info.m_szEndDebug; Drop(h); if (!server) state = 5;
        }
    }
    void ServerResponded(HServerListRequest request, int index) override {
        if (request != query || state != 1 || rows.size() >= 128) return;
        auto* d = SteamMatchmakingServers()->GetServerDetails(request, index);
        if (!d || !d->m_bHadSuccessfulResponse || !d->m_steamID.IsValid()) return;
        std::string tags = d->m_szGameTags;
        if (tags.rfind(expectedTags, 0) != 0) return;
        std::string tail = tags.substr(expectedTags.size()); int occupancy = -1;
        if (tail.rfind("players=", 0) != 0) return;
        try { size_t used = 0; occupancy = std::stoi(tail.substr(8), &used);
            if (used != tail.size() - 8) return; } catch (...) { return; }
        if (occupancy < 0 || occupancy > 2 || d->m_nMaxPlayers != 2) return;
        uint64_t id = d->m_steamID.ConvertToUint64();
        for (const auto& r : rows) if (r.id == id) return;
        rows.push_back({id, Clean(d->GetName()), Clean(d->m_szMap), occupancy, 2});
    }
    void ServerFailedToRespond(HServerListRequest, int) override {}
    void RefreshComplete(HServerListRequest request, EMatchMakingServerResponse response) override {
        if (request != query || state != 1) return;
        finished = true; // ReleaseRequest вызывается после возврата из callback.
        if (response == eServerFailedToRespond) { error = "Steam list request failed"; state = 5; }
        else state = 2;
    }
    void Tags() {
        std::string tags = expectedTags + "players=" + std::to_string(players);
        SteamGameServer()->SetGameTags(tags.c_str());
    }
    void Pump() {
        if (server) SteamGameServer_RunCallbacks(); else SteamAPI_RunCallbacks();
        if (state == 5) return;
        if (server && !published) {
            if (loggedOn && SteamGameServer()->BLoggedOn()) {
                listen = net->CreateListenSocketP2P(0, 0, nullptr);
                Check(listen != k_HSteamListenSocket_Invalid, "Steam listen failed");
                auto* s = SteamGameServer();
                s->SetServerName("Strategy PR7"); s->SetMapName("Grid6x6");
                s->SetMaxPlayerCount(2); s->SetPasswordProtected(false);
                s->SetKeyValue("PROJECT_TAG", project.c_str());
                s->SetKeyValue("BUILD_ID", build.c_str()); s->SetKeyValue("GAME_MODE", "TurnBased");
                Tags(); Advertise(s, true, 0); published = true; state = 6;
                std::fprintf(stdout, "[STEAM PUBLISHED] id=%llu\n",
                    static_cast<unsigned long long>(s->GetSteamID().ConvertToUint64()));
            } else if (Clock::now() > deadline) { error = "Steam login timeout"; state = 5; }
        }
        if (!server && (state == 1 || state == 3) && Clock::now() > deadline) {
            Leave(); error = "Search/join timeout"; state = 5;
        }
        if (finished) CancelSearch();
    }
};
std::unique_ptr<Runtime> runtime;
template<class F> int Guard(F f) {
    try { return f(); }
    catch (const std::exception& e) { error = e.what(); if (runtime) runtime->state = 5; return -1; }
    catch (...) { error = "native exception"; if (runtime) runtime->state = 5; return -1; }
}
void Stop() {
    runtime.reset();
    if (initialized) {
        if (serverMode) { Advertise(SteamGameServer(), false, 0); SteamGameServer()->LogOff(); SteamGameServer_Shutdown(); }
        else SteamAPI_Shutdown();
    }
    initialized = false;
}
}
extern "C" {
int p7_init(int server, const char* project, const char* build, const char* token) {
    return Guard([&] {
        Check(!initialized, "Steam already initialized");
        Check(project && *project && build && *build, "metadata missing");
        std::string tags = std::string(project) + "," + build + ",players=2";
        Check(tags.size() < 120 && !std::strchr(project, ',') && !std::strchr(build, ','), "invalid gametags");
        serverMode = server != 0;
        Check(serverMode ? InitServer(&SteamGameServer_Init) : SteamAPI_Init(), "Steam initialization failed");
        initialized = true;
        try {
            runtime = std::make_unique<Runtime>(serverMode, project, build);
            if (serverMode) {
                auto* s = SteamGameServer();
                const char* product = std::getenv("STEAM_PRODUCT");
                const char* mod = std::getenv("STEAM_MOD_DIR");
                s->SetProduct(product && *product ? product : "client-server-game");
                s->SetGameDescription("Turn based strategy");
                s->SetModDir(mod && *mod ? mod : "client-server-game"); s->SetDedicatedServer(true);
                if (token && *token) s->LogOn(token); else s->LogOnAnonymous();
            }
            SteamNetworkingUtils()->InitRelayNetworkAccess();
        } catch (...) { Stop(); throw; }
        error.clear(); return 1;
    });
}
void p7_shutdown() { Stop(); }
void p7_pump() { Guard([] { Check(bool(runtime), "not initialized"); runtime->Pump(); return 1; }); }
int p7_state() { return runtime ? runtime->state : 5; }
int p7_error(char* out, int cap) { return Text(error, out, cap); }
int p7_search() { return Guard([] {
    Check(runtime && !runtime->server && (runtime->state == 0 || runtime->state == 2 || runtime->state == 5), "busy");
    runtime->Leave(); error.clear(); runtime->state = 1;
    runtime->deadline = Clock::now() + std::chrono::seconds(20);
    runtime->query = SteamMatchmakingServers()->RequestInternetServerList(SteamUtils()->GetAppID(), nullptr, 0, runtime.get());
    Check(runtime->query != nullptr, "request did not start"); return 1;
}); }
int p7_count() { return runtime ? static_cast<int>(runtime->rows.size()) : 0; }
int p7_row(int index, char* out, int cap) { return Guard([&] {
    Check(runtime && index >= 0 && index < static_cast<int>(runtime->rows.size()), "bad result index");
    auto& r = runtime->rows[index]; std::ostringstream s;
    s << r.id << '|' << r.name << '|' << r.map << '|' << r.players << '|' << r.max;
    return Text(s.str(), out, cap);
}); }
int p7_join(int index) { return Guard([&] {
    Check(runtime && !runtime->server && runtime->state == 2, "not ResultsReady");
    Check(index >= 0 && index < static_cast<int>(runtime->rows.size()), "bad selection");
    auto r = runtime->rows[index]; Check(r.players < r.max, "session full");
    SteamNetworkingIdentity id; id.Clear(); id.SetSteamID64(r.id);
    runtime->state = 3; runtime->deadline = Clock::now() + std::chrono::seconds(20);
    runtime->connection = runtime->net->ConnectP2P(id, 0, 0, nullptr);
    Check(runtime->connection != k_HSteamNetConnection_Invalid, "ConnectP2P failed");
    Check(runtime->net->SetConnectionPollGroup(runtime->connection, runtime->group), "poll assignment failed"); return 1;
}); }
void p7_leave() { Guard([] { if (runtime) runtime->Leave(); return 1; }); }
int p7_send(uint32_t peer, const uint8_t* data, int size) { return Guard([&] {
    Check(runtime && data && size > 0 && size <= 1024, "invalid send");
    auto h = runtime->server ? peer : runtime->connection;
    if (!runtime->peers.count(h)) return -1;
    // Потеря отдельной unreliable-отправки не переводит весь сервер в Error.
    return runtime->net->SendMessageToConnection(h, data, size,
        k_nSteamNetworkingSend_UnreliableNoNagle, nullptr) == k_EResultOK ? 1 : -1;
}); }
int p7_recv(uint32_t* peer, uint8_t* out, int cap) { return Guard([&] {
    Check(runtime && peer && out && cap >= 1024, "invalid receive buffer");
    SteamNetworkingMessage_t* m = nullptr;
    int n = runtime->net->ReceiveMessagesOnPollGroup(runtime->group, &m, 1);
    Check(n >= 0, "receive failed"); if (!n) return 0;
    int size = m->m_cbSize;
    if (size > 0 && size <= 1024) { *peer = m->m_conn; std::memcpy(out, m->m_pData, size); }
    m->Release(); return size > 0 && size <= 1024 ? size : 0;
}); }
int p7_closed(uint32_t* peer) {
    if (!runtime || !peer || runtime->closed.empty()) return 0;
    *peer = runtime->closed.front(); runtime->closed.pop_front(); return 1;
}
void p7_drop(uint32_t peer) { Guard([&] { if (runtime) runtime->Drop(peer); return 1; }); }
void p7_players(int n) { Guard([&] {
    if (runtime && runtime->server && n >= 0 && n <= 2 && runtime->players != n) {
        runtime->players = n; if (runtime->published) runtime->Tags();
    } return 1;
}); }
int p7_details(uint32_t peer, char* out, int cap) {
    if (!runtime) return -1;
    return runtime->net->GetDetailedConnectionStatus(runtime->server ? peer : runtime->connection, out, cap);
}
}
