using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;
using Newtonsoft.Json.Linq;
using UnityEngine;
using UnityEngine.UIElements;

[RequireComponent(typeof(UIDocument), typeof(StrategyConnection))]
[DefaultExecutionOrder(100)]
public sealed class StrategyScreen : MonoBehaviour
{
    [SerializeField] StyleSheet theme = null;

    [SerializeField] StrategyBoard world = null;
    Image preview;
    bool previewing;
    const int CellCount = 49;
    static readonly string[] Maps = { "Равнина", "Речная долина" };
    static readonly string[] Rules = { "Стандарт — 6 раундов", "Быстрая — 4 раунда" };
    static readonly string[] Relations = { "Мир", "Война", "Союз" };
    static readonly string[] Technologies = { "Логистика", "Инженерия", "Металлургия" };
    static readonly int[] ResearchCost = { 3, 5, 6 };
    static readonly string[] Events =
    {
        "", "На карте появился ресурс.", "Бедствие разрушило постройку.",
        "Появились налётчики.", "Фестиваль принёс по 1 золоту."
    };

    StrategyConnection session;
    VisualElement root, browser, match, board, orders, congress, results, rooms, steamServers;
    Label status, summary, wallet, selected, report, ranking, agenda, winner, chatLog;
    TextField chatInput;
    Button send, create;
    DropdownField map, rules, target;
    readonly Button[] research = new Button[3];
    readonly Button[] diplomacy = new Button[3];
    readonly JArray[] visibleUnits = new JArray[CellCount];
    readonly Queue<string> messages = new Queue<string>();
    Button move, attack, upgrade, farm, lab, road, bridge, flatten, end, yes, no;
    JArray shownRooms;
    IReadOnlyList<string> shownSteamRows;
    JObject drawnState;
    uint shownRoom;
    int selectedCell = -1, selectedUnit = -1;
    bool drawnReady, drawnIdle, dirty;

    void OnEnable()
    {
        session = GetComponent<StrategyConnection>();
        root = GetComponent<UIDocument>().rootVisualElement?.Q<VisualElement>("strategy-mount");
        if (root == null)
        {
            Debug.LogError("Назначьте Panel Settings и исходный UXML в UI Document.");
            return;
        }

        root.Clear();
        root.AddToClassList("strategy");
        if (theme != null && !root.styleSheets.Contains(theme)) root.styleSheets.Add(theme);

        var header = Row(root);
        Heading(header, "Пошаговая стратегия 4X");
        status = AddLabel(header, "Подключитесь к серверу");
        status.AddToClassList("status");
        var content = new ScrollView();
        content.AddToClassList("content");
        root.Add(content);

        browser = new VisualElement();
        content.Add(browser);
        BuildBrowser(browser);

        match = new VisualElement();
        content.Add(match);
        BuildMatch(match);

        shownRooms = null;
        shownSteamRows = null;
        drawnState = null;
        shownRoom = 0;
        ResetRoom();
        dirty = true;
        session.StatusChanged += ShowStatus;
        session.ChatReceived += ReceiveChat;
    }

    void OnDisable()
    {
        if (session == null) return;
        session.StatusChanged -= ShowStatus;
        session.ChatReceived -= ReceiveChat;
        session.Disconnect();
    }

    void BuildBrowser(VisualElement parent)
    {
        var connection = Card(parent, "Подключение");
        var ipFields = Row(connection);
        var host = Field(ipFields, "IPv4 или хост", "127.0.0.1");
        var port = Field(ipFields, "Порт", "54000");
        var pin = Field(connection, "Публичный PIN", "");
        var links = Row(connection);
        AddButton(links, "Подключить IP", () => session.OpenIp(host.value, port.value, pin.value));
        AddButton(links, "Steam Internet", () => session.SearchSteam(lan: false));
        AddButton(links, "Steam LAN", () => session.SearchSteam(lan: true));
        AddButton(links, "Отключиться", session.Disconnect);
        steamServers = new VisualElement();
        connection.Add(steamServers);

        AddButton(connection, "Показать / скрыть макет уровня", TogglePreview);
        preview = CreateMap(connection);
        previewing = false;
        Show(preview, false);

        var lobby = Card(parent, "Игровые комнаты");
        var options = Row(lobby);
        map = Dropdown(options, "Карта", Maps);
        rules = Dropdown(options, "Правила", Rules);
        create = AddButton(options, "Создать комнату", () => session.CreateRoom(map.index, rules.index));
        rooms = new VisualElement();
        lobby.Add(rooms);
    }

    Image CreateMap(VisualElement parent)
    {
        var image = new Image { image = world.Texture, scaleMode = ScaleMode.StretchToFill };
        image.AddToClassList("board-image");
        parent.Add(image);
        return image;
    }

    void TogglePreview()
    {
        previewing = !previewing;
        Show(preview, previewing);
        if (!previewing)
        {
            world.Clear();
            return;
        }

        // Local art sample, deliberately independent of the live match.
        var terrain = new string[CellCount];
        for (int i = 0; i < CellCount; i++) terrain[i] = "p....";
        foreach (int i in new[] { 7, 9, 10, 15, 20, 29, 30, 37, 40, 43 }) terrain[i] = "h....";
        foreach (int i in new[] { 22, 23, 25, 26, 27, 38 }) terrain[i] = "w....";
        terrain[0] = "p0c..";
        terrain[1] = "p0lr+";
        terrain[6] = "p1c..";
        terrain[7] = "h0f..";
        terrain[24] = "p3c..";
        terrain[25] = "w2.b.";
        terrain[45] = "p2c..";
        terrain[48] = "?????";
        var sample = new JArray[CellCount];
        sample[0] = new JArray(0, 0, 0, 10, 3, 1);
        sample[5] = new JArray(3, 1, 5, 6, -1, 1);
        sample[25] = new JArray(5, 2, 25, 13, -1, 2);
        sample[31] = new JArray(6, 3, 31, 10, -1, 1);
        sample[40] = new JArray(7, 4, 40, 7, -1, 1);
        world.Render(string.Concat(terrain), sample, 1, 0);
    }

    void BuildMatch(VisualElement parent)
    {
        var top = Card(parent, "Партия");
        var line = Row(top);
        summary = AddLabel(line, "");
        AddButton(line, "Выйти из комнаты", session.LeaveRoom);
        wallet = AddLabel(top, "");
        report = AddLabel(top, "");
        report.AddToClassList("wrap");

        var columns = Row(parent);
        columns.AddToClassList("columns");
        var mapCard = Card(columns, "Карта");
        mapCard.AddToClassList("map-card");
        Image mapImage = CreateMap(mapCard);
        board = mapImage;
        mapImage.RegisterCallback<ClickEvent>(evt =>
        {
            if (evt.button != 0 || session.State == null || session.State.Value<int>("phase") == 0) return;
            int index = world.Pick(mapImage, evt.localPosition);
            if (index >= 0 && session.State.Value<string>("board")[index * 5] != '?')
                SelectCell(index);
        });
        selected = AddLabel(mapCard, "");
        selected.AddToClassList("wrap");
        var legend = AddLabel(mapCard, "Игроки 1 / 2 / 3 — синий, красный, зелёный. Серый — стража, фиолетовый — налётчики. Жёлтая рамка отмечает цель.");
        legend.AddToClassList("wrap");

        var side = new VisualElement();
        side.AddToClassList("sidebar");
        columns.Add(side);
        orders = Card(side, "Действия");
        var unitRow = Row(orders);
        move = AddButton(unitRow, "Шаг · 1–2 ОД", () => session.Act("MOVE", selectedUnit, selectedCell));
        attack = AddButton(unitRow, "Атака · 2 ОД", () => session.Act("ATTACK", selectedUnit, selectedCell));
        upgrade = AddButton(unitRow, "Улучшить · 5 золота", () => session.Act("UPGRADE", selectedUnit));
        var buildings = Row(orders);
        farm = AddButton(buildings, "Ферма · 4", () => session.Act("BUILD", selectedCell, 0));
        lab = AddButton(buildings, "Лаборатория · 5", () => session.Act("BUILD", selectedCell, 1));
        var works = Row(orders);
        road = AddButton(works, "Дорога · 2", () => session.Act("TERRAIN", selectedCell, 0));
        bridge = AddButton(works, "Мост · 4", () => session.Act("TERRAIN", selectedCell, 1));
        flatten = AddButton(works, "Выровнять · 3", () => session.Act("TERRAIN", selectedCell, 2));
        Heading(orders, "Технологии");
        for (int i = 0; i < research.Length; i++)
        {
            int id = i;
            research[i] = AddButton(orders, Technologies[i], () => session.Act("RESEARCH", id));
        }

        Heading(orders, "Дипломатия");
        target = Dropdown(orders, "Сторона", new[] { "Игрок 1", "Игрок 2", "Игрок 3", "Нейтральный город" });
        target.RegisterValueChangedCallback(_ => dirty = true);
        var relations = Row(orders);
        for (int i = 0; i < diplomacy.Length; i++)
        {
            int relation = i;
            diplomacy[i] = AddButton(relations, Relations[i], () => session.Act("DIPLO", target.index, relation));
        }
        end = AddButton(orders, "Завершить ход", () => session.Act("END"));

        congress = Card(side, "Международный конгресс");
        agenda = AddLabel(congress, "");
        agenda.AddToClassList("wrap");
        var vote = Row(congress);
        yes = AddButton(vote, "За", () => session.Act("VOTE", 1));
        no = AddButton(vote, "Против", () => session.Act("VOTE", 0));

        var leaders = Card(side, "Рейтинг");
        ranking = AddLabel(leaders, "");
        ranking.AddToClassList("wrap");
        results = Card(side, "Итоги партии");
        winner = AddLabel(results, "");
        winner.AddToClassList("wrap");

        var chat = Card(parent, "Чат комнаты");
        chatLog = AddLabel(chat, "");
        chatLog.AddToClassList("wrap");
        chatLog.enableRichText = false;
        var compose = Row(chat);
        chatInput = Field(compose, "Сообщение", "");
        chatInput.RegisterCallback<KeyDownEvent>(evt =>
        {
            if (evt.keyCode != KeyCode.Return && evt.keyCode != KeyCode.KeypadEnter) return;
            SendChat();
            evt.StopPropagation();
        });
        send = AddButton(compose, "Отправить", SendChat);
    }

    void LateUpdate()
    {
        if (root == null) return;
        JObject state = session.State;
        bool ready = session.Ready;
        bool idle = session.Idle;

        if (!ReferenceEquals(shownSteamRows, session.SteamRows))
        {
            bool changed = !SameRows(shownSteamRows, session.SteamRows);
            shownSteamRows = session.SteamRows;
            if (changed) DrawSteam();
        }
        if (!ReferenceEquals(shownRooms, session.Rooms))
        {
            bool changed = !JToken.DeepEquals(shownRooms, session.Rooms);
            shownRooms = session.Rooms;
            if (changed) DrawRooms();
        }
        if (!dirty && ReferenceEquals(drawnState, state) && drawnReady == ready && drawnIdle == idle) return;

        dirty = false;
        drawnState = state;
        drawnReady = ready;
        drawnIdle = idle;
        Show(browser, state == null);
        Show(match, state != null);
        create.SetEnabled(idle);

        uint room = state?.Value<uint>("room") ?? 0;
        if (room != shownRoom)
        {
            shownRoom = room;
            previewing = false;
            Show(preview, false);
            world.Clear();
            ResetRoom();
        }
        if (state != null) DrawMatch(state);
    }

    void DrawSteam()
    {
        steamServers.Clear();
        for (int i = 0; i < shownSteamRows.Count; i++)
        {
            int index = i;
            string[] row = shownSteamRows[index].Split('|');
            string label = row.Length == 5 ? $"{row[1]} · {row[2]} · {row[3]}/{row[4]}" : shownSteamRows[index];
            AddButton(steamServers, label, () => session.JoinSteam(index));
        }
    }

    static bool SameRows(IReadOnlyList<string> a, IReadOnlyList<string> b)
    {
        if (a == null || a.Count != b.Count) return false;
        for (int i = 0; i < a.Count; i++) if (a[i] != b[i]) return false;
        return true;
    }

    void DrawRooms()
    {
        rooms.Clear();
        if (shownRooms.Count == 0) AddLabel(rooms, "Открытых комнат пока нет.");
        foreach (JArray row in shownRooms)
        {
            uint room = (uint)row[0];
            AddButton(rooms, $"Комната {room} · {Maps[(int)row[1]]} · {Rules[(int)row[2]]} · {row[3]}/{row[4]}",
                () => session.JoinRoom(room));
        }
    }

    void DrawMatch(JObject state)
    {
        int phase = state.Value<int>("phase");
        int you = state.Value<int>("you");
        int round = state.Value<int>("round");
        int seconds = state.Value<int>("left");
        string phaseName = phase switch
        {
            0 => "Ожидаем 3 участников",
            1 => $"Раунд {round} · ход игрока {state.Value<int>("active") + 1} · {seconds} с",
            2 => $"Конгресс · {seconds} с до закрытия",
            _ => "Партия завершена"
        };
        summary.text = $"Комната {shownRoom} · вы игрок {you + 1} · {phaseName}";
        wallet.text = $"{state.Value<int>("gold")} золота · {state.Value<int>("science")} науки";

        int policies = state.Value<int>("policies");
        string eventText = Events[state.Value<int>("event")];
        string lastVote = state.Value<int>("lastVote") switch
        {
            0 => "Последняя резолюция отклонена.",
            1 => "Последняя резолюция принята.",
            _ => ""
        };
        report.text = $"Событие раунда  {eventText}\n" +
            $"Резолюции  доход {Flag(policies, 0)} · ограничение урона {Flag(policies, 1)}. {lastVote}";
        Show(report, phase > 0);
        Show(board.parent, phase > 0);
        Show(orders, phase == 1);
        Show(congress, phase == 2);
        Show(results, phase == 3);
        send.SetEnabled(session.Idle);

        DrawRanking((JArray)state["rank"], (JArray)state["stats"], state.Value<int>("winner"), phase);
        if (phase > 0) DrawBoard(state.Value<string>("board"), (JArray)state["units"], you);
        if (phase == 1) DrawOrders(state, you);
        if (phase == 2)
        {
            int vote = state.Value<int>("vote");
            agenda.text = state.Value<int>("proposal") == 1
                ? "Дополнительные 2 золота за раунд."
                : "Урон игроков снижается на 1.";
            agenda.text += vote < 0 ? "\nВыберите голос." : (vote == 1 ? "\nВаш голос за." : "\nВаш голос против.");
            yes.SetEnabled(session.Idle && vote < 0);
            no.SetEnabled(session.Idle && vote < 0);
        }
    }

    void DrawBoard(string snapshot, JArray units, int you)
    {
        Array.Clear(visibleUnits, 0, visibleUnits.Length);
        bool hasSelectedUnit = false;
        foreach (JArray unit in units)
        {
            visibleUnits[(int)unit[2]] = unit;
            if ((int)unit[0] == selectedUnit && (int)unit[1] == you) hasSelectedUnit = true;
        }
        if (!hasSelectedUnit) selectedUnit = -1;
        if (selectedCell >= 0 && snapshot[selectedCell * 5] == '?') selectedCell = -1;

        world.Render(snapshot, visibleUnits, selectedCell, selectedUnit);
        selected.text = "Выберите свою фигурку, затем клетку назначения.";
        if (selectedCell < 0) return;
        int offset = selectedCell * 5;
        string terrain = snapshot[offset] switch { 'p' => "равнина", 'h' => "холм", _ => "вода" };
        char owner = snapshot[offset + 1];
        string side = owner == '.' ? "свободна" : owner == '3' ? "нейтральная" : $"игрок {owner - '0' + 1}";
        string building = snapshot[offset + 2] switch
        {
            'c' => " · город", 'f' => " · ферма", 'l' => " · лаборатория", _ => ""
        };
        string work = snapshot[offset + 3] switch { 'r' => " · дорога", 'b' => " · мост", _ => "" };
        string resource = snapshot[offset + 4] == '+' ? " · ресурс" : "";
        selected.text = $"Клетка {selectedCell} · {terrain} · {side}{building}{work}{resource}";
        JArray occupant = visibleUnits[selectedCell];
        if (occupant != null)
            selected.text += $"\nЮнит {occupant[0]} · {occupant[3]} HP · уровень {occupant[5]}";
        foreach (JArray unit in units)
            if ((int)unit[0] == selectedUnit)
                selected.text += $"\nВыбран юнит {selectedUnit} · {unit[4]} ОД · уровень {unit[5]}";
    }

    void SelectCell(int cell)
    {
        selectedCell = cell;
        JArray unit = visibleUnits[cell];
        if (unit != null && (int)unit[1] == session.State?.Value<int>("you"))
            selectedUnit = (int)unit[0];
        dirty = true;
    }

    void DrawOrders(JObject state, int you)
    {
        bool canAct = session.CanAct;
        bool cell = selectedCell >= 0;
        bool unit = selectedUnit >= 0;
        int tech = state.Value<int>("tech");
        var relations = (JArray)state["relations"];
        var offers = (JArray)state["offers"];
        int other = target.index;

        move.SetEnabled(canAct && cell && unit);
        attack.SetEnabled(canAct && cell && unit);
        upgrade.SetEnabled(canAct && unit && HasTech(tech, 2));
        farm.SetEnabled(canAct && cell);
        lab.SetEnabled(canAct && cell);
        road.SetEnabled(canAct && cell);
        bridge.SetEnabled(canAct && cell && HasTech(tech, 1));
        flatten.SetEnabled(canAct && cell && HasTech(tech, 1));
        end.SetEnabled(canAct);

        for (int i = 0; i < research.Length; i++)
        {
            bool learned = HasTech(tech, i);
            research[i].text = learned ? $"{Technologies[i]} · изучено" : $"{Technologies[i]} · {ResearchCost[i]} науки";
            research[i].SetEnabled(canAct && !learned && (i == 0 || HasTech(tech, i - 1))
                && state.Value<int>("science") >= ResearchCost[i]);
        }

        string offer = other < 3 && (int)offers[other] >= 0
            ? $" · предложено {Relations[(int)offers[other]]}" : "";
        target.label = other == you ? "Выберите другую сторону" : $"Отношения  {Relations[(int)relations[other]]}{offer}";
        for (int i = 0; i < diplomacy.Length; i++)
            diplomacy[i].SetEnabled(canAct && other != you && i != (int)relations[other]);
    }

    void DrawRanking(JArray rank, JArray stats, int winnerId, int phase)
    {
        var leaders = new StringBuilder();
        var totals = new StringBuilder(winnerId >= 0 ? $"Победил игрок {winnerId + 1}" : "Победитель не определён");
        foreach (JArray row in rank)
        {
            int player = (int)row[0];
            string marker = (int)row[3] == 1 ? " · выбыл" : (int)row[2] == 1 ? "" : " · отключён";
            if (phase == 0)
                leaders.AppendLine($"Игрок {player + 1} · {((int)row[2] == 1 ? "в комнате" : "свободно")}");
            else
                leaders.AppendLine($"Игрок {player + 1} · {row[1]} очков{marker}");
            if (phase != 3) continue;
            foreach (JArray score in stats)
            {
                if ((int)score[0] != player) continue;
                totals.Append($"\nИгрок {player + 1} · зданий {score[1]} · уничтожено юнитов {score[2]} · технологий {score[3]}");
                totals.Append($" · работ {score[4]} · улучшений {score[5]}");
                break;
            }
        }
        ranking.text = leaders.ToString().TrimEnd();
        winner.text = totals.ToString();
    }

    void ResetRoom()
    {
        selectedCell = selectedUnit = -1;
        messages.Clear();
        chatLog.text = "";
        chatInput.SetValueWithoutNotify("");
    }

    void ReceiveChat(int player, string message)
    {
        uint room = session.State.Value<uint>("room");
        if (shownRoom != room)
        {
            shownRoom = room;
            previewing = false;
            Show(preview, false);
            world.Clear();
            ResetRoom();
        }
        messages.Enqueue($"Игрок {player + 1}  {message}");
        while (messages.Count > 10) messages.Dequeue();
        chatLog.text = string.Join("\n", messages);
    }

    void SendChat()
    {
        if (session.Say(chatInput.value)) chatInput.SetValueWithoutNotify("");
    }

    void ShowStatus(string message) => status.text = message;
    static bool HasTech(int mask, int id) => (mask & (1 << id)) != 0;
    static string Flag(int mask, int id) => HasTech(mask, id) ? "действует" : "—";

    static void Show(VisualElement view, bool visible)
    {
        view.style.display = visible ? DisplayStyle.Flex : DisplayStyle.None;
    }

    static VisualElement Card(VisualElement parent, string title)
    {
        var card = new VisualElement();
        card.AddToClassList("card");
        parent.Add(card);
        Heading(card, title);
        return card;
    }

    static VisualElement Row(VisualElement parent)
    {
        var row = new VisualElement();
        row.AddToClassList("row");
        parent.Add(row);
        return row;
    }

    static void Heading(VisualElement parent, string text) => AddLabel(parent, text).AddToClassList("heading");

    static Label AddLabel(VisualElement parent, string text)
    {
        var label = new Label(text);
        parent.Add(label);
        return label;
    }

    static Button AddButton(VisualElement parent, string text, Action onClick)
    {
        var button = new Button(onClick) { text = text };
        parent.Add(button);
        return button;
    }

    static TextField Field(VisualElement parent, string label, string value)
    {
        var field = new TextField(label) { value = value };
        field.AddToClassList("field");
        parent.Add(field);
        return field;
    }

    static DropdownField Dropdown(VisualElement parent, string label, IEnumerable<string> values)
    {
        var field = new DropdownField(label, new List<string>(values), 0);
        parent.Add(field);
        return field;
    }
}
