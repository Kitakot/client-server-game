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
enum class SearchKind { Internet, Lan, Favorites };
const char* SearchName(SearchKind kind) {
    switch (kind) {
    case SearchKind::Lan: return "lan";
    case SearchKind::Favorites: return "favorites";
    default: return "internet";
    }
}
struct Row { uint64_t id; std::string name, map; int players, max; };
std::string error;
bool initialized = false, serverMode = false;
bool TraceSteam() {
    const char* value = std::getenv("PR7_STEAM_TRACE");
    return serverMode && value && std::strcmp(value, "1") == 0;
}
// Dedicated servers must not probe the uninitialized user SteamAPI context first.
STEAM_DEFINE_GAMESERVER_INTERFACE_ACCESSOR(ISteamNetworkingUtils*, Pr7ServerNetworkingUtils,
    STEAMNETWORKINGUTILS_INTERFACE_VERSION)
template<class F> auto SteamCall(const char* name, F&& f) {
    if (TraceSteam()) { std::fprintf(stderr, "[STEAM CALL] begin %s\n", name); std::fflush(stderr); }
    if constexpr (std::is_void_v<std::invoke_result_t<F>>) {
        f();
        if (TraceSteam()) { std::fprintf(stderr, "[STEAM CALL] end %s\n", name); std::fflush(stderr); }
    } else {
        auto result = f();
        if (TraceSteam()) { std::fprintf(stderr, "[STEAM CALL] end %s\n", name); std::fflush(stderr); }
        return result;
    }
}
void SteamDebug(ESteamNetworkingSocketsDebugOutputType level, const char* message) {
    std::fprintf(stderr, "[STEAM NET %d] %s\n", int(level), message); std::fflush(stderr);
}
void Check(bool ok, const char* text) { if (!ok) throw std::runtime_error(text); }
int Text(const std::string& s, char* out, int cap) {
    if (!out || cap <= 0 || s.size() >= static_cast<size_t>(cap)) return -1;
    std::memcpy(out, s.c_str(), s.size() + 1); return static_cast<int>(s.size());
}
std::string Clean(std::string s) {
    for (char& c : s) if (c == '|' || c == '\n' || c == '\r') c = ' ';
    return s;
}
const char* SearchResponseName(EMatchMakingServerResponse response) {
    switch (response) {
    case eServerResponded: return "eServerResponded";
    case eServerFailedToRespond: return "eServerFailedToRespond";
    case eNoServersListedOnMasterServer: return "eNoServersListedOnMasterServer";
    default: return "unknown";
    }
}
std::string Address(uint32 ip, uint16 port) {
    return std::to_string((ip >> 24) & 255) + "." + std::to_string((ip >> 16) & 255) +
        "." + std::to_string((ip >> 8) & 255) + "." + std::to_string(ip & 255) +
        ":" + std::to_string(port);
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
    const int capacity;
    bool firstPump = true, firstReceive = true;
    Clock::time_point nextLoginReport = Clock::now();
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
    uint32 searchAppId = 0;
    int listed = -1, responded = 0, failed = 0, accepted = 0, rejected = 0;
    std::string searchType = "internet", searchPhase = "NotStarted", searchResponse = "none";
    std::deque<std::string> searchLogs;
    size_t droppedLogs = 0;
    CCallbackManual<Runtime, SteamNetConnectionStatusChangedCallback_t> clientNet;
    CCallbackManual<Runtime, SteamNetConnectionStatusChangedCallback_t, true> serverNet;
    CCallbackManual<Runtime, SteamServersConnected_t, true> login;
    CCallbackManual<Runtime, SteamServerConnectFailure_t, true> loginFailure;
    CCallbackManual<Runtime, SteamServersDisconnected_t, true> disconnected;
    Runtime(bool s, int maxPlayers, std::string p, std::string b)
        : server(s), capacity(maxPlayers), project(p), build(b) {
        expectedTags = project + "," + build + ",";
        net = SteamCall("NetworkingSockets accessor", [&] {
            return server ? SteamGameServerNetworkingSockets() : SteamNetworkingSockets();
        });
        Check(net != nullptr, "Steam Networking Sockets unavailable");
        group = SteamCall("CreatePollGroup", [&] { return net->CreatePollGroup(); });
        Check(group != k_HSteamNetPollGroup_Invalid, "poll group failed");
        if (server) {
            serverNet.Register(this, &Runtime::Net);
            login.Register(this, &Runtime::LoggedOn);
            loginFailure.Register(this, &Runtime::LoginFailed);
            disconnected.Register(this, &Runtime::Disconnected);
        } else clientNet.Register(this, &Runtime::Net);
    }
    void LoggedOn(SteamServersConnected_t*) {
        loggedOn = true;
        std::fprintf(stderr, "[STEAM CALLBACK] SteamServersConnected\n"); std::fflush(stderr);
    }
    void LoginFailed(SteamServerConnectFailure_t* e) {
        error = "Steam login failed, EResult=" + std::to_string(int(e->m_eResult)); state = 5;
        std::fprintf(stderr, "[STEAM CALLBACK] %s retrying=%d\n", error.c_str(), int(e->m_bStillRetrying)); std::fflush(stderr);
    }
    void Disconnected(SteamServersDisconnected_t* e) {
        loggedOn = false;
        error = "Steam backend disconnected, EResult=" + std::to_string(int(e->m_eResult)); state = 5;
        std::fprintf(stderr, "[STEAM CALLBACK] %s\n", error.c_str()); std::fflush(stderr);
    }
    void SearchLog(const std::string& line) {
        // Bound memory for public App IDs with many unrelated servers.
        if (searchLogs.size() == 1024) { searchLogs.pop_front(); ++droppedLogs; }
        searchLogs.push_back("[STEAM SEARCH] " + line);
    }
    void ReadListedCount() {
        if (query) listed = SteamMatchmakingServers()->GetServerCount(query);
    }
    std::string SearchSummary() const {
        if (searchPhase == "NotStarted") return "Steam search has not started.";
        std::ostringstream s;
        s << "type=" << searchType << " appId=" << searchAppId << " phase=" << searchPhase
          << "\nlisted=" << listed << " responded=" << responded << " failed=" << failed
          << " accepted=" << accepted << " rejected=" << rejected
          << "\ncallback=" << searchResponse << " logsDropped=" << droppedLogs;
        if (searchPhase == "Searching") s << "\nSearch is still running; counts are provisional.";
        else if (searchPhase == "Cancelled" || searchPhase == "Timeout" || searchPhase == "Error")
            s << "\nSearch did not finish normally; this is a partial result.";
        else if (listed == 0) s << "\nSteam returned no server entries for this request.";
        else if (responded == 0 && failed > 0)
            s << "\nSteam listed servers, but none answered the query.";
        else if (responded > 0 && accepted == 0)
            s << "\nAll responding entries were rejected; inspect REJECT reasons in Console.";
        else if (accepted > 0) s << "\nCompatible servers found; inspect ACCEPT lines in Console.";
        return s.str();
    }
    void BeginSearch(SearchKind kind) {
        listed = -1; responded = failed = accepted = rejected = 0;
        droppedLogs = 0; searchLogs.clear();
        searchAppId = SteamUtils()->GetAppID();
        searchType = SearchName(kind);
        searchPhase = "Searching"; searchResponse = "none";
        SearchLog("BEGIN type=" + searchType + " appId=" + std::to_string(searchAppId) +
            " expectedTagsPrefix=\"" + Clean(expectedTags) + "\" expectedMaxPlayers=" +
            std::to_string(capacity) + " filters=none");
    }
    void CancelSearch() {
        if (query) {
            ReadListedCount();
            if (searchPhase == "Searching") {
                searchPhase = "Cancelled";
                SearchLog("CANCEL " + SearchSummary());
            }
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
        SteamCall("close connections", [&] { Leave(); });
        clientNet.Unregister(); serverNet.Unregister();
        login.Unregister(); loginFailure.Unregister(); disconnected.Unregister();
        if (listen != k_HSteamListenSocket_Invalid)
            SteamCall("CloseListenSocket", [&] { return net->CloseListenSocket(listen); });
        if (group != k_HSteamNetPollGroup_Invalid)
            SteamCall("DestroyPollGroup", [&] { return net->DestroyPollGroup(group); });
    }
    void Net(SteamNetConnectionStatusChangedCallback_t* e) {
        auto h = e->m_hConn; auto s = e->m_info.m_eState;
        if (server && s == k_ESteamNetworkingConnectionState_Connecting) {
            if (!published || peers.size() >= static_cast<size_t>(capacity) || e->m_info.m_hListenSocket != listen) {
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
            if (net->GetDetailedConnectionStatus(h, text, sizeof(text)) == 0) {
                std::fprintf(stdout, "[STEAM ROUTE] %s\n", text);
                std::fflush(stdout);
            }
        }
        if (s == k_ESteamNetworkingConnectionState_ClosedByPeer ||
            s == k_ESteamNetworkingConnectionState_ProblemDetectedLocally) {
            error = e->m_info.m_szEndDebug; Drop(h); if (!server) state = 5;
        }
    }
    void ServerResponded(HServerListRequest request, int index) override {
        if (request != query || state != 1) return;
        ++responded; ReadListedCount();
        auto* d = SteamMatchmakingServers()->GetServerDetails(request, index);
        std::ostringstream details;
        details << "index=" << index;
        if (d) {
            details << " name=\"" << Clean(d->GetName()) << "\" appId=" << d->m_nAppID
                << " steamId=" << d->m_steamID.ConvertToUint64()
                << " validSteamId=" << d->m_steamID.IsValid()
                << " successful=" << d->m_bHadSuccessfulResponse
                << " query=" << Address(d->m_NetAdr.GetIP(), d->m_NetAdr.GetQueryPort())
                << " game=" << Address(d->m_NetAdr.GetIP(), d->m_NetAdr.GetConnectionPort())
                << " tags=\"" << Clean(d->m_szGameTags) << "\""
                << " map=\"" << Clean(d->m_szMap) << "\""
                << " steamPlayers=" << d->m_nPlayers << " maxPlayers=" << d->m_nMaxPlayers;
        }
        auto reject = [&](const char* reason) {
            ++rejected; SearchLog(std::string("REJECT reason=") + reason + " " + details.str());
        };
        if (rows.size() >= 128) { reject("result_limit_128"); return; }
        if (!d) { reject("missing_server_details"); return; }
        if (!d->m_bHadSuccessfulResponse) { reject("unsuccessful_query_response"); return; }
        if (!d->m_steamID.IsValid()) { reject("invalid_steam_id"); return; }
        std::string tags = d->m_szGameTags;
        if (tags.rfind(expectedTags, 0) != 0) { reject("tags_prefix_mismatch"); return; }
        std::string tail = tags.substr(expectedTags.size()); int occupancy = -1;
        if (tail.rfind("players=", 0) != 0) { reject("missing_players_tag"); return; }
        try { size_t used = 0; occupancy = std::stoi(tail.substr(8), &used);
            if (used != tail.size() - 8) { reject("invalid_players_tag"); return; }
        } catch (...) { reject("invalid_players_tag"); return; }
        if (occupancy < 0 || occupancy > capacity) { reject("players_out_of_range"); return; }
        if (d->m_nMaxPlayers != capacity) { reject("max_players_mismatch"); return; }
        uint64_t id = d->m_steamID.ConvertToUint64();
        for (const auto& r : rows) if (r.id == id) { reject("duplicate_steam_id"); return; }
        rows.push_back({id, Clean(d->GetName()), Clean(d->m_szMap), occupancy, capacity});
        ++accepted; SearchLog("ACCEPT " + details.str());
    }
    void ServerFailedToRespond(HServerListRequest request, int index) override {
        if (request != query || state != 1) return;
        ++failed; ReadListedCount();
        auto* d = SteamMatchmakingServers()->GetServerDetails(request, index);
        std::string address = d ? Address(d->m_NetAdr.GetIP(), d->m_NetAdr.GetQueryPort()) : "unknown";
        SearchLog("NO_RESPONSE index=" + std::to_string(index) + " query=" + address);
    }
    void RefreshComplete(HServerListRequest request, EMatchMakingServerResponse response) override {
        if (request != query || state != 1) return;
        ReadListedCount();
        searchResponse = std::string(SearchResponseName(response)) + "(" + std::to_string(int(response)) + ")";
        searchPhase = "Complete";
        SearchLog("COMPLETE " + SearchSummary());
        finished = true; // ReleaseRequest вызывается после возврата из callback.
        if (response == eServerFailedToRespond) { error = "Steam list request failed"; state = 5; }
        else state = 2;
    }
    void Tags() {
        std::string tags = expectedTags + "players=" + std::to_string(players);
        SteamGameServer()->SetGameTags(tags.c_str());
    }
    void Pump() {
        bool report = TraceSteam() && !published && Clock::now() >= nextLoginReport;
        if (server) {
            if (firstPump || report) SteamCall("SteamGameServer_RunCallbacks", [] { SteamGameServer_RunCallbacks(); });
            else SteamGameServer_RunCallbacks();
        } else SteamAPI_RunCallbacks();
        firstPump = false;
        if (state == 5) return;
        if (server && !published) {
            bool backendLoggedOn = false;
            if (loggedOn || report) {
                if (report) backendLoggedOn = SteamCall("BLoggedOn", [] { return SteamGameServer()->BLoggedOn(); });
                else backendLoggedOn = SteamGameServer()->BLoggedOn();
            }
            if (report) {
                nextLoginReport = Clock::now() + std::chrono::seconds(5);
                auto remaining = std::chrono::duration_cast<std::chrono::seconds>(deadline - Clock::now()).count();
                std::fprintf(stderr, "[STEAM LOGIN] callback=%d loggedOn=%d remaining=%llds\n",
                    int(loggedOn), int(backendLoggedOn), static_cast<long long>(remaining)); std::fflush(stderr);
            }
            if (loggedOn && backendLoggedOn) {
                listen = SteamCall("CreateListenSocketP2P", [&] { return net->CreateListenSocketP2P(0, 0, nullptr); });
                Check(listen != k_HSteamListenSocket_Invalid, "Steam listen failed");
                auto* s = SteamGameServer();
                SteamCall("publish metadata", [&] {
                    s->SetServerName("Strategy PR7"); s->SetMapName(capacity == 2 ? "Grid6x6" : "4X Lobbies");
                    s->SetMaxPlayerCount(capacity); s->SetPasswordProtected(false);
                    s->SetKeyValue("PROJECT_TAG", project.c_str());
                    s->SetKeyValue("BUILD_ID", build.c_str()); s->SetKeyValue("GAME_MODE", "TurnBased");
                    Tags();
                });
                SteamCall("advertise on", [&] { Advertise(s, true, 0); }); published = true; state = 6;
                std::fprintf(stdout, "[STEAM PUBLISHED] id=%llu\n",
                    static_cast<unsigned long long>(s->GetSteamID().ConvertToUint64()));
                std::fflush(stdout);
            } else if (Clock::now() > deadline) {
                error = "Steam login timeout"; state = 5;
                std::fprintf(stderr, "[STEAM ERROR] %s\n", error.c_str()); std::fflush(stderr);
            }
        }
        if (!server && (state == 1 || state == 3) && Clock::now() > deadline) {
            if (state == 1) {
                ReadListedCount(); searchPhase = "Timeout";
                SearchLog("TIMEOUT " + SearchSummary());
            }
            Leave(); error = "Search/join timeout"; state = 5;
        }
        if (finished) CancelSearch();
        if (!server) ReadListedCount();
    }
};
std::unique_ptr<Runtime> runtime;
template<class F> int Guard(F f) {
    try { return f(); }
    catch (const std::exception& e) {
        error = e.what(); if (runtime) runtime->state = 5;
        if (serverMode) { std::fprintf(stderr, "[STEAM ERROR] %s\n", error.c_str()); std::fflush(stderr); }
        return -1;
    }
    catch (...) { error = "native exception"; if (runtime) runtime->state = 5; return -1; }
}
void Stop() {
    SteamCall("destroy runtime", [] { runtime.reset(); });
    if (initialized) {
        if (serverMode) {
            SteamCall("advertise off", [] { Advertise(SteamGameServer(), false, 0); });
            SteamCall("LogOff", [] { SteamGameServer()->LogOff(); });
            SteamCall("SteamGameServer_Shutdown", [] { SteamGameServer_Shutdown(); });
        }
        else SteamAPI_Shutdown();
    }
    initialized = false;
}
int StartSearch(SearchKind kind) {
    Check(runtime && !runtime->server && (runtime->state == 0 || runtime->state == 2 || runtime->state == 5), "busy");
    runtime->Leave(); error.clear(); runtime->state = 1;
    runtime->BeginSearch(kind);
    runtime->deadline = Clock::now() + std::chrono::seconds(20);
    auto* browser = SteamMatchmakingServers();
    const char* method = nullptr;
    switch (kind) {
    case SearchKind::Lan:
        method = "RequestLANServerList";
        runtime->query = browser->RequestLANServerList(runtime->searchAppId, runtime.get());
        break;
    case SearchKind::Favorites:
        method = "RequestFavoritesServerList";
        runtime->query = browser->RequestFavoritesServerList(runtime->searchAppId, nullptr, 0, runtime.get());
        break;
    default:
        method = "RequestInternetServerList";
        runtime->query = browser->RequestInternetServerList(runtime->searchAppId, nullptr, 0, runtime.get());
        break;
    }
    if (!runtime->query) {
        runtime->searchPhase = "Error";
        runtime->SearchLog(std::string("START_FAILED ") + method + " returned null");
    }
    Check(runtime->query != nullptr, "request did not start"); return 1;
}
}
extern "C" {
int p7_init(int profile, const char* project, const char* build, const char* token) {
    return Guard([&] {
        Check(!initialized, "Steam already initialized");
        Check(project && *project && build && *build, "metadata missing");
        Check(profile >= P7_DEMO_CLIENT && profile <= P7_STRATEGY_SERVER, "unknown Steam profile");
        const int capacity = profile >= P7_STRATEGY_CLIENT ? 32 : 2;
        std::string tags = std::string(project) + "," + build + ",players=" + std::to_string(capacity);
        Check(tags.size() < 120 && !std::strchr(project, ',') && !std::strchr(build, ','), "invalid gametags");
        serverMode = profile == P7_DEMO_SERVER || profile == P7_STRATEGY_SERVER;
        Check(SteamCall("Steam API initialization", [] {
            return serverMode ? InitServer(&SteamGameServer_Init) : SteamAPI_Init();
        }), "Steam initialization failed");
        initialized = true;
        try {
            runtime = std::make_unique<Runtime>(serverMode, capacity, project, build);
            if (serverMode) {
                auto* s = SteamGameServer();
                const char* product = std::getenv("STEAM_PRODUCT");
                const char* mod = std::getenv("STEAM_MOD_DIR");
                s->SetProduct(product && *product ? product : "client-server-game");
                s->SetGameDescription("Turn based strategy");
                s->SetModDir(mod && *mod ? mod : "client-server-game"); s->SetDedicatedServer(true);
                std::fprintf(stderr, "[STEAM CONFIG] appId=%u product=%s modDir=%s login=%s\n",
                    SteamGameServerUtils()->GetAppID(), product && *product ? product : "client-server-game",
                    mod && *mod ? mod : "client-server-game", token && *token ? "token" : "anonymous"); std::fflush(stderr);
                if (token && *token) SteamCall("LogOn", [&] { s->LogOn(token); });
                else SteamCall("LogOnAnonymous", [&] { s->LogOnAnonymous(); });
            }
            auto* utils = SteamCall("NetworkingUtils accessor", [] {
                return serverMode ? Pr7ServerNetworkingUtils() : SteamNetworkingUtils();
            });
            Check(utils != nullptr, "Steam Networking Utils unavailable");
            if (serverMode) utils->SetDebugOutputFunction(k_ESteamNetworkingSocketsDebugOutputType_Warning, SteamDebug);
            SteamCall("InitRelayNetworkAccess", [&] { utils->InitRelayNetworkAccess(); });
        } catch (const std::exception& e) {
            if (serverMode) { std::fprintf(stderr, "[STEAM ERROR] init: %s\n", e.what()); std::fflush(stderr); }
            Stop(); throw;
        } catch (...) { Stop(); throw; }
        error.clear(); return 1;
    });
}
void p7_shutdown() { Stop(); }
void p7_pump() { Guard([] { Check(bool(runtime), "not initialized"); runtime->Pump(); return 1; }); }
int p7_state() { return runtime ? runtime->state : 5; }
int p7_error(char* out, int cap) { return Text(error, out, cap); }
int p7_search() { return Guard([] { return StartSearch(SearchKind::Internet); }); }
int p7_search_lan() { return Guard([] { return StartSearch(SearchKind::Lan); }); }
int p7_search_favorites() { return Guard([] { return StartSearch(SearchKind::Favorites); }); }
int p7_search_summary(char* out, int cap) {
    return Text(runtime ? runtime->SearchSummary() : "Steam is not initialized.", out, cap);
}
int p7_search_log(char* out, int cap) {
    if (!runtime || runtime->searchLogs.empty()) return 0;
    int n = Text(runtime->searchLogs.front(), out, cap);
    if (n >= 0) runtime->searchLogs.pop_front();
    return n;
}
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
    int n;
    if (runtime->server && runtime->firstReceive) {
        runtime->firstReceive = false;
        n = SteamCall("ReceiveMessagesOnPollGroup first call", [&] {
            return runtime->net->ReceiveMessagesOnPollGroup(runtime->group, &m, 1);
        });
    } else n = runtime->net->ReceiveMessagesOnPollGroup(runtime->group, &m, 1);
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
    if (runtime && runtime->server && n >= 0 && n <= runtime->capacity && runtime->players != n) {
        runtime->players = n; if (runtime->published) runtime->Tags();
    } return 1;
}); }
int p7_details(uint32_t peer, char* out, int cap) {
    if (!runtime) return -1;
    return runtime->net->GetDetailedConnectionStatus(runtime->server ? peer : runtime->connection, out, cap);
}
}
