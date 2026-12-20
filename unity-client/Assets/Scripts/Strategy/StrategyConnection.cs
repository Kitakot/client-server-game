using System;
using System.Collections.Generic;
using System.Globalization;
using System.Net;
using System.Text;
using Newtonsoft.Json.Linq;
using UnityEngine;

public sealed class StrategyConnection : MonoBehaviour
{
    [SerializeField] string steamProject = "team07";
    [SerializeField] string steamBuild = "pr7-4x-v1";

    public event Action<string> StatusChanged;
    public event Action<int, string> ChatReceived;
    public JObject State { get; private set; }
    public JArray Rooms { get; private set; } = new JArray();
    public IReadOnlyList<string> SteamRows { get; private set; } = Array.Empty<string>();
    public bool CanBrowseSteam => steam != null && !awaitingConnection;
    public bool Ready => ip?.Ready == true || steam?.Ready == true;
    public bool Idle => Ready && lobbyRequest == null && pendingCommand == null;
    public bool CanAct => Idle && State?.Value<int>("phase") == 1 &&
        State.Value<int>("active") == State.Value<int>("you");

    SecureUdpClient ip;
    Pr7SteamService steam;
    bool awaitingConnection;
    string lobbyRequest, pendingCommand;
    uint pendingSequence, expectedRoom, chatCursor;
    double nextPoll, nextRetry, lastReply, requestDeadline, connectDeadline;
    static double Now => Time.realtimeSinceStartupAsDouble;
    uint Room => State.Value<uint>("room");

    public void OpenIp(string host, string portText, string pin)
    {
        if (!int.TryParse(portText, out int port) || port < 1 || port > 65535)
        {
            StatusChanged?.Invoke("Укажите порт от 1 до 65535.");
            return;
        }

        Disconnect();
        try
        {
            ip = new SecureUdpClient(host.Trim(), port, pin.Trim());
            WaitForTransport(10);
        }
        catch (Exception ex) { Fail(ex.Message); }
    }

    public void SearchSteam(bool lan)
    {
        try
        {
            if (steam == null || !CanBrowseSteam || Ready)
            {
                Disconnect();
                steam = new Pr7SteamService(steamProject, steamBuild, Debug.Log, strategy: true);
            }

            SteamRows = Array.Empty<string>();
            if (lan) steam.SearchLan();
            else steam.Search();
            StatusChanged?.Invoke("Поиск серверов Steam…");
        }
        catch (Exception ex) { Fail(ex.Message); }
    }

    public void JoinSteam(int index)
    {
        if (!CanBrowseSteam || steam.State != 2) return;
        try
        {
            steam.Join(index);
            SteamRows = Array.Empty<string>();
            WaitForTransport(20);
        }
        catch (Exception ex) { Fail(ex.Message); }
    }

    void WaitForTransport(int seconds)
    {
        Application.runInBackground = true;
        awaitingConnection = true;
        connectDeadline = Now + seconds;
        StatusChanged?.Invoke("Подключение к серверу…");
    }

    public void CreateRoom(int map, int rules)
    {
        if (Idle && State == null) BeginLobbyRequest($"CREATE|{map}|{rules}|3", 0);
    }

    public void JoinRoom(uint room)
    {
        if (Idle && State == null) BeginLobbyRequest($"JOIN|{room}", room);
    }

    public void LeaveRoom()
    {
        if (Idle && State != null) BeginLobbyRequest($"LEAVE|{Room}", Room);
    }

    void BeginLobbyRequest(string command, uint room)
    {
        lobbyRequest = command;
        expectedRoom = room;
        ScheduleRetry();
    }

    public void Act(string action, params int[] args)
    {
        if (action == "VOTE")
        {
            if (!Idle || State?.Value<int>("phase") != 2 || State.Value<int>("vote") != -1) return;
        }
        else if (!CanAct) return;

        pendingSequence = checked(State.Value<uint>("ack") + 1);
        pendingCommand = $"ACT|{Room}|{pendingSequence}|{State.Value<uint>("turn")}|{action}";
        foreach (int arg in args) pendingCommand += "|" + arg.ToString(CultureInfo.InvariantCulture);
        ScheduleRetry();
    }

    public bool Say(string message)
    {
        if (!Idle || State == null || string.IsNullOrWhiteSpace(message)) return false;
        byte[] bytes = Encoding.UTF8.GetBytes(message);
        if (bytes.Length > 120)
        {
            StatusChanged?.Invoke("Сообщение длиннее 120 байт UTF-8.");
            return false;
        }

        string hex = BitConverter.ToString(bytes).Replace("-", "").ToLowerInvariant();
        pendingSequence = checked(State.Value<uint>("ack") + 1);
        pendingCommand = $"SAY|{Room}|{pendingSequence}|{hex}";
        ScheduleRetry();
        return true;
    }

    void ScheduleRetry()
    {
        nextRetry = 0;
        requestDeadline = Now + 5;
    }

    void Update()
    {
        if (ip == null && steam == null) return;
        try
        {
            ip?.Pump();
            steam?.Pump();

            if (steam?.State == 5)
            {
                Fail(steam.Error);
                return;
            }
            if (awaitingConnection)
            {
                if (!Ready)
                {
                    if (Now >= connectDeadline) Fail(ip?.Status ?? steam?.Error ?? "Нет подключения.");
                    return;
                }
                awaitingConnection = false;
                lastReply = Now;
                nextPoll = 0;
                StatusChanged?.Invoke("Сервер подключён.");
            }
            if (!Ready)
            {
                if (steam != null && steam.State == 2) ReadSteamRows();
                else if (ip != null) Fail(ip.Status);
                return;
            }

            for (int i = 0; i < 64; i++)
            {
                byte[] data = Receive();
                if (data == null) break;
                HandleReply(JObject.Parse(Encoding.UTF8.GetString(data)));
                if (!Ready) return;
            }

            string retry = lobbyRequest ?? pendingCommand;
            if (retry != null && Now >= requestDeadline)
            {
                Fail("Истёк срок подтверждения запроса. Подключитесь снова.");
                return;
            }
            if (Now - lastReply >= 10)
            {
                Fail("Сервер перестал отвечать.");
                return;
            }
            if (retry != null && Now >= nextRetry)
            {
                nextRetry = Now + 0.25;
                Send(retry);
            }
            if (lobbyRequest == null && Now >= nextPoll)
            {
                nextPoll = Now + (State == null ? 1 : 0.35);
                if (State == null) Send("LIST");
                else
                {
                    Send($"STATE|{Room}");
                    if (chatCursor < State.Value<uint>("chat")) Send($"CHAT|{Room}|{chatCursor}");
                }
            }
        }
        catch (Exception ex) { Fail(ex.Message); }
    }

    void ReadSteamRows()
    {
        if (Now < nextPoll) return;
        nextPoll = Now + 0.5;
        var rows = new List<string>();
        for (int i = 0; i < steam.Count; i++) rows.Add(steam.Row(i));
        SteamRows = rows;
        StatusChanged?.Invoke(rows.Count == 0 ? steam.SearchDiagnostics : "Выберите сервер Steam.");
    }

    byte[] Receive()
    {
        if (steam != null) return steam.Receive();
        if (ip.Available == 0) return null;
        IPEndPoint source = null;
        return ip.Receive(ref source);
    }

    void Send(string command)
    {
        byte[] data = Encoding.ASCII.GetBytes("4X|" + command);
        if (steam != null) steam.Send(data);
        else ip.Send(data, data.Length, ip.Server);
    }

    void HandleReply(JObject reply)
    {
        lastReply = Now;
        bool leaving = lobbyRequest != null && lobbyRequest.StartsWith("LEAVE|", StringComparison.Ordinal);

        switch (reply.Value<string>("type"))
        {
            case "lobbies":
                if (State == null && lobbyRequest == null) Rooms = (JArray)reply["rooms"];
                break;
            case "state":
                if (leaving || (State == null && lobbyRequest == null)) break;
                uint room = reply.Value<uint>("room");
                long revision = reply.Value<long>("rev");
                if (expectedRoom != 0 && room != expectedRoom) break;
                if (State != null && (room != Room || revision < State.Value<long>("rev"))) break;

                lobbyRequest = null;
                expectedRoom = 0;
                if (State != null && revision == State.Value<long>("rev"))
                    reply["left"] = Math.Min(State.Value<int>("left"), reply.Value<int>("left"));
                State = reply;

                if (pendingCommand != null && reply.Value<uint>("ack") == pendingSequence)
                {
                    pendingCommand = null;
                    StatusChanged?.Invoke(DescribeResult(reply.Value<string>("result")));
                }
                break;
            case "chat":
                if (State == null || reply.Value<uint>("room") != Room) break;
                uint id = reply.Value<uint>("id");
                if (id <= chatCursor) break;
                chatCursor = id;
                string hex = reply.Value<string>("hex");
                var bytes = new byte[hex.Length / 2];
                for (int i = 0; i < bytes.Length; i++)
                    bytes[i] = Convert.ToByte(hex.Substring(i * 2, 2), 16);
                ChatReceived?.Invoke(reply.Value<int>("from"), Encoding.UTF8.GetString(bytes));
                nextPoll = 0;
                break;
            case "left":
                if (leaving && reply.Value<uint>("room") == expectedRoom) Disconnect();
                break;
            case "error":
                string error = reply.Value<string>("code");
                if (State != null && (error == "no_room" || error == "not_joined"))
                    Fail(DescribeResult(error));
                else
                {
                    if (State == null) lobbyRequest = null;
                    else if (pendingCommand != null) pendingCommand = null;
                    StatusChanged?.Invoke(DescribeResult(error));
                }
                break;
        }
    }

    static string DescribeResult(string code) => code switch
    {
        "ok" => "Сервер принял команду.",
        "room_closed" => "Партия уже началась.",
        "not_joined" => "Место в комнате освобождено.",
        "no_room" => "Комната закрыта.",
        "stale_turn" => "Этот ход уже завершился.",
        "not_your_turn" => "Дождитесь своего хода.",
        "range" => "Нужна соседняя клетка.",
        "blocked" => "Клетка недоступна для прохода.",
        "hidden" => "Цель скрыта туманом войны.",
        "bad_tile" => "Работа на выбранной клетке недоступна.",
        "bad_unit" => "Юнит недоступен.",
        "ap" => "Недостаточно очков действия.",
        "gold" => "Недостаточно золота.",
        "science" => "Недостаточно науки.",
        "no_enemy" => "На клетке нет враждебного юнита.",
        "prerequisite" => "Сначала изучите требуемую технологию.",
        "guarded" => "Сначала победите стражу города.",
        "neutral_defeated" => "Нейтральный город уже захвачен.",
        "chat_limit" => "Подождите перед отправкой сообщения.",
        _ => code ?? "Неизвестный ответ сервера."
    };

    void Fail(string message)
    {
        Disconnect();
        StatusChanged?.Invoke(message);
    }

    public void Disconnect()
    {
        try
        {
            if (Ready)
            {
                byte[] leave = Encoding.ASCII.GetBytes("LEAVE");
                if (steam != null) steam.Send(leave);
                else ip.Send(leave, leave.Length, ip.Server);
            }
        }
        catch (Exception) { }
        ip?.Dispose();
        steam?.Dispose();
        ip = null;
        steam = null;
        State = null;
        Rooms = new JArray();
        SteamRows = Array.Empty<string>();
        awaitingConnection = false;
        lobbyRequest = pendingCommand = null;
        chatCursor = expectedRoom = 0;
        nextPoll = 0;
        StatusChanged?.Invoke("Соединение закрыто.");
    }

    void OnDestroy() => Disconnect();
}