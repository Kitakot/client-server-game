# Unity-клиент пошаговой 4X на троих

Сервер создаёт независимые лобби и запускает партию автоматически, когда в комнате три участника. Он хранит карту, считает ход, проверяет действия и выдаёт каждому игроку его видимую часть мира. Один сервер обслуживает до восьми комнат. Рейтинг и итоговая статистика относятся к текущей партии.

## 1. Запуск сервера

Соберите цель `pr7_server` с `PR7=ON` по [инструкции развёртывания](Deployment.md). Для первого запуска используйте профиль `ip`. Передайте клиенту адрес, UDP-порт `54000` и публичный ключ сервера из файла с pin. IP-профиль принимает и старую технодемку, и команды 4X. Клиент 4X начинает обмен командой `4X|LIST`.

Для Steam соберите сервер и клиентский плагин с `PR7_WITH_STEAM=ON` и запустите `pr7_server steam-4x`. Клиент создаёт `new Pr7SteamService("team07", "pr7-4x-v1", Debug.Log, strategy: true)`. При переопределении `PROJECT_TAG` или `BUILD_ID` передайте клиенту те же значения. Список Steam показывает серверы. Список игровых лобби появляется после `Search` → `Join(index)` → `Ready` → `4X|LIST`. Вместимость, отображаемая Steam, относится к подключениям ко всему серверу. Каждая игровая комната вмещает троих.

| Параметр лобби | Значения |
| --- | --- |
| `map` | `0` — «Равнина», `1` — «Речная долина» с водой и местами для мостов |
| `rules` | `0` — Стандарт, 6 раундов и два конгресса. `1` — Быстрая партия, 4 раунда и один конгресс |
| `players` | `3`. Сервер запускает матч при заполнении всех мест |

## 2. Сцена и транспорт

1. Откройте `unity-client` в версии Unity из `ProjectSettings/ProjectVersion.txt`. Проверьте `game_security.dll` и `libcrypto-3-x64.dll` в `Assets/Plugins/x86_64` для Windows x64. Для Steam разверните актуальные `pr7_steam.dll` и `steam_api64.dll`.
2. Создайте сцену `Strategy4X`. Добавьте в неё объект `StrategySession` и Canvas с панелями подключения, лобби, карты, конгресса и результатов. Добавьте сцену в Unity Build Profiles. Демонстрационная сцена `Pr7Session` использует другие компоненты обмена.
3. Используйте `SecureUdpClient` из `Assets/Scripts/Security`. Для разбора ответов установите через Package Manager пакет `com.unity.nuget.newtonsoft-json`. Поля `units`, `rank`, `stats` и `rooms` в ответах представлены массивами числовых кортежей. Их можно читать через `JArray`.
4. Добавьте скрипт ниже в `Assets/Scripts/Strategy/StrategyConnection.cs` и прикрепите его к `StrategySession`. В Inspector заполните `host`, `port` и `serverPin`. Для Steam используйте подключение из `Assets/Scripts/Pr7/Pr7Client.cs` в режиме `strategy: true`, затем подключите тот же обработчик JSON. В Steam `Receive()` возвращает `null`, когда очередь пуста, `Send(data)` принимает массив целиком, а `Dispose()` закрывает соединение. Запускайте опрос и отсчёт сетевого тайм-аута после `Ready`.

```csharp
using System;
using System.Globalization;
using System.Net;
using System.Text;
using Newtonsoft.Json.Linq;
using UnityEngine;

public sealed class StrategyConnection : MonoBehaviour
{
    [SerializeField] string host = "127.0.0.1";
    [SerializeField] int port = 54000;
    [SerializeField] string serverPin = "";

    public event Action<JObject> StateChanged;
    public event Action<JArray> LobbiesChanged;
    public event Action<int, string> ChatReceived;
    public event Action<string> StatusChanged;
    public JObject State { get; private set; }
    public bool CanSubmit => State != null && pendingAction == null && lobbyRequest == null;

    SecureUdpClient wire;
    string lobbyRequest;
    string pendingAction;
    uint pendingSequence;
    uint chatCursor;
    double nextPoll, nextRetry, lastReply, requestDeadline;
    static double Now => Time.realtimeSinceStartupAsDouble;

    public void Connect()
    {
        Close();
        Application.runInBackground = true;
        try { wire = new SecureUdpClient(host, port, serverPin); }
        catch (Exception ex) { StatusChanged?.Invoke(ex.Message); }
        lastReply = Now;
        nextPoll = nextRetry = 0;
    }

    public void CreateLobby(int map, int rules)
    {
        if (State == null) BeginLobbyRequest($"CREATE|{map}|{rules}|3");
    }

    public void JoinLobby(uint room)
    {
        if (State == null) BeginLobbyRequest($"JOIN|{room}");
    }
    public void LeaveLobby()
    {
        if (State != null && lobbyRequest == null)
            BeginLobbyRequest($"LEAVE|{State.Value<uint>("room")}");
    }

    void BeginLobbyRequest(string command)
    {
        if (wire == null || !wire.Ready || lobbyRequest != null || pendingAction != null) return;
        lobbyRequest = command;
        nextRetry = 0;
        requestDeadline = Now + 5;
    }

    public void Act(string action, params int[] args)
    {
        if (!CanSubmit) return;
        int phase = State.Value<int>("phase");
        if (action == "VOTE")
        {
            if (phase != 2 || State.Value<int>("vote") != -1) return;
        }
        else if (phase != 1 || State.Value<int>("active") != State.Value<int>("you"))
        {
            return;
        }
        pendingSequence = checked(State.Value<uint>("ack") + 1);
        pendingAction = $"ACT|{State.Value<uint>("room")}|{pendingSequence}|{State.Value<uint>("turn")}|{action}";
        foreach (int arg in args) pendingAction += "|" + arg.ToString(CultureInfo.InvariantCulture);
        nextRetry = 0;
        requestDeadline = Now + 5;
    }

    public void Say(string text)
    {
        if (!CanSubmit || string.IsNullOrWhiteSpace(text)) return;
        byte[] bytes = Encoding.UTF8.GetBytes(text);
        if (bytes.Length > 120)
        {
            StatusChanged?.Invoke("Сообщение длиннее 120 байт.");
            return;
        }
        string hex = BitConverter.ToString(bytes).Replace("-", "").ToLowerInvariant();
        pendingSequence = checked(State.Value<uint>("ack") + 1);
        pendingAction = $"SAY|{State.Value<uint>("room")}|{pendingSequence}|{hex}";
        nextRetry = 0;
        requestDeadline = Now + 5;
    }

    void Send(string command)
    {
        byte[] data = Encoding.ASCII.GetBytes("4X|" + command);
        wire.Send(data, data.Length, wire.Server);
    }

    void Update()
    {
        if (wire == null) return;
        try
        {
            wire.Pump();
            if (wire.Ready)
            {
                for (int i = 0; i < 64 && wire.Available > 0; i++)
                {
                    IPEndPoint source = null;
                    byte[] data = wire.Receive(ref source);
                    Handle(JObject.Parse(Encoding.UTF8.GetString(data)));
                    if (wire == null) return;
                }
                if (Now >= nextRetry && (lobbyRequest != null || pendingAction != null))
                {
                    nextRetry = Now + 0.25;
                    Send(lobbyRequest ?? pendingAction);
                }
                if (Now >= nextPoll && lobbyRequest == null)
                {
                    nextPoll = Now + (State == null ? 1 : 0.35);
                    if (State == null) Send("LIST");
                    else
                    {
                        uint room = State.Value<uint>("room");
                        Send($"STATE|{room}");
                        if (chatCursor < State.Value<uint>("chat")) Send($"CHAT|{room}|{chatCursor}");
                    }
                }
            }
            bool requestExpired = (lobbyRequest != null || pendingAction != null) && Now >= requestDeadline;
            if (Now - lastReply >= 10 || requestExpired)
            {
                string message = wire.Ready ? "Сервер не ответил." : wire.Status;
                Close();
                StatusChanged?.Invoke(message);
            }
        }
        catch (Exception ex)
        {
            Close();
            StatusChanged?.Invoke(ex.Message);
        }
    }

    void Handle(JObject reply)
    {
        lastReply = Now;
        string type = reply.Value<string>("type");
        bool leaving = lobbyRequest != null && lobbyRequest.StartsWith("LEAVE|", StringComparison.Ordinal);
        switch (type)
        {
            case "lobbies":
                if (State == null && lobbyRequest == null) LobbiesChanged?.Invoke((JArray)reply["rooms"]);
                break;
            case "state":
                if (State == null && lobbyRequest == null) break;
                if (lobbyRequest != null && lobbyRequest.StartsWith("JOIN|", StringComparison.Ordinal) &&
                    reply.Value<uint>("room").ToString(CultureInfo.InvariantCulture) != lobbyRequest.Substring(5))
                    break;
                if (State != null && (reply.Value<uint>("room") != State.Value<uint>("room") ||
                    reply.Value<long>("rev") < State.Value<long>("rev"))) break;
                if (leaving) break;
                lobbyRequest = null;
                string result = null;
                if (pendingAction != null && reply.Value<uint>("ack") == pendingSequence)
                {
                    pendingAction = null;
                    result = reply.Value<string>("result");
                }
                if (State != null && reply.Value<long>("rev") == State.Value<long>("rev"))
                    reply["left"] = Math.Min(State.Value<int>("left"), reply.Value<int>("left"));
                State = reply;
                StateChanged?.Invoke(State);
                if (result != null) StatusChanged?.Invoke(result);
                break;
            case "chat":
                if (State == null || reply.Value<uint>("room") != State.Value<uint>("room")) break;
                uint id = reply.Value<uint>("id");
                if (id <= chatCursor) break;
                chatCursor = id;
                string hex = reply.Value<string>("hex");
                var bytes = new byte[hex.Length / 2];
                for (int i = 0; i < bytes.Length; i++)
                    bytes[i] = Convert.ToByte(hex.Substring(2 * i, 2), 16);
                ChatReceived?.Invoke(reply.Value<int>("from"), Encoding.UTF8.GetString(bytes));
                nextPoll = 0;
                break;
            case "left":
                if (leaving && reply.Value<uint>("room") == State.Value<uint>("room")) Close();
                break;
            case "error":
                string error = reply.Value<string>("code");
                if (leaving || (State != null && (error == "no_room" || error == "not_joined")))
                    Close();
                else if (State == null)
                    lobbyRequest = null;
                StatusChanged?.Invoke(error);
                break;
        }
    }

    public void Close()
    {
        if (wire != null)
        {
            try
            {
                if (wire.Ready)
                {
                    byte[] leave = Encoding.ASCII.GetBytes("LEAVE");
                    wire.Send(leave, leave.Length, wire.Server);
                }
            }
            catch (Exception) { }
            wire.Dispose();
        }
        wire = null;
        State = null;
        lobbyRequest = pendingAction = null;
        pendingSequence = chatCursor = 0;
        StateChanged?.Invoke(null);
    }

    void OnDestroy() => Close();
}
```

Подпишитесь на события в `OnEnable` вашей панели и отпишитесь в `OnDisable`. Когда `StateChanged` передал `null`, вернитесь к панели подключения с кнопкой `Connect()`. Для чата отключите форматирование `Rich Text` у компонента вывода. При смене лобби очистите историю чата и выбранную клетку.

## 3. Снимок и работа с картой

| Поле ответа `state` | Значение |
| --- | --- |
| `room`, `you`, `rev` | ID комнаты, номер вашего места 0–2 и версия состояния |
| `map`, `rules` | Карта 0 «Равнина» или 1 «Речная долина». Правила 0 стандартные (6 раундов) или 1 быстрые (4 раунда) |
| `phase`, `turn`, `round` | Фаза 0 лобби, 1 ходы, 2 конгресс, 3 финиш. `turn` передаётся в командах, `round` выводится пользователю |
| `active`, `left` | Активный игрок и оставшиеся секунды. В лобби, конгрессе и после финиша `active = -1` |
| `ack`, `result` | Последняя обработанная команда этого игрока и её результат |
| `gold`, `science`, `tech` | Ваши ресурсы и маска изученных технологий |
| `board`, `units` | Видимая карта и юниты. Строка карты пустая до старта |
| `relations`, `offers` | Ваши отношения с игроками 0–2 и нейтральным городом 3. `offers[p]` показывает входящее предложение от места `p` или `-1` |
| `event` | 0 ещё нет события, 1 появился ресурс, 2 бедствие разрушило постройку, 3 появились налётчики, 4 фестиваль дал по 1 золоту |
| `proposal`, `policies`, `vote`, `lastVote` | Номер резолюции, маска действующих резолюций, ваш голос и итог последнего голосования. `-1` означает отсутствие голоса или результата |
| `rank`, `stats`, `winner` | Рейтинг в порядке мест, итоговые показатели и слот победителя. До финиша победитель равен `-1`, статистика пуста |
| `chat` | Номер последнего сообщения комнаты. По этому полю клиент определяет, есть ли новые сообщения |

1. На Canvas создайте сетку 7×7. Свяжите координаты и номер клетки формулой `cell = y * 7 + x`. Если кнопки создаются сверху вниз, первой строке соответствует `y = 0`.
2. Для клетки `i` прочитайте пять символов с позиции `i * 5`. Формат `ландшафт, владелец, здание, улучшение, ресурс`. Например, `p0lr+` означает равнину игрока 0 с лабораторией, дорогой и ресурсом. Все значения отсутствия обозначены точкой.

| Позиция | Значения |
| --- | --- |
| Ландшафт | `p` равнина, `h` холм, `w` вода |
| Владелец | `0`–`2` игрок, `3` нейтральный город, `.` свободная клетка |
| Здание | `c` столица или нейтральный город, `f` ферма, `l` лаборатория |
| Улучшение | `r` дорога, `b` мост |
| Ресурс | `+` ресурс |

3. Для `?????` отобразите туман и очистите прежние данные клетки. На каждом снимке убирайте маркеры юнитов, которых больше нет в `units`. Юнит приходит как `[id, owner, cell, hp, ap, level]`. `owner = 4` обозначает налётчиков. У чужих юнитов `ap = -1`. Радиус обзора юнита равен двум клеткам по Манхэттену. Снимок включает прямых союзников.
4. Включайте кнопки игровых действий при `phase == 1 && active == you && CanSubmit`. Чат доступен и в лобби. Разрешайте голосование при `phase == 2 && vote == -1 && CanSubmit`. При отображении обратного отсчёта берите `left` из свежего снимка. Ноль на таймере не даёт клиенту права самостоятельно передавать ход.

В `GridLayoutGroup` задайте `Fixed Column Count = 7`. Создайте 49 экземпляров префаба клетки с кнопкой и отдельными слоями для владельца, постройки и юнита. Привяжите обработчик каждой кнопки к её индексу. При обработке `StateChanged` сначала очистите маркеры, затем прочитайте видимые клетки и разместите юниты по полю `cell`. Этот фрагмент извлекает данные для одного прохода отрисовки.

```csharp
string board = state.Value<string>("board");
if (board.Length == 7 * 7 * 5)
{
    for (int cell = 0; cell < 7 * 7; ++cell)
    {
        int start = cell * 5;
        if (board[start] == '?')
        {
            DrawFog(cell);
            continue;
        }
        DrawTile(cell, board[start], board[start + 1], board[start + 2],
            board[start + 3], board[start + 4] == '+');
    }
    foreach (JArray unit in (JArray)state["units"])
        DrawUnit((int)unit[0], (int)unit[1], (int)unit[2],
            (int)unit[3], (int)unit[4], (int)unit[5]);
}
```

Реализуйте `DrawFog`, `DrawTile` и `DrawUnit` в компоненте карты через обновление его 49 кнопок. Для перемещения и атаки сохраните отдельно ID своего юнита и индекс целевой клетки. Для строительства и работ на местности требуется только индекс клетки. Сбрасывайте выбранный ID, если юнит пропал из снимка. Держите компонент, подписанный на `StateChanged`, на постоянном объекте `StrategySession`, чтобы он мог переключать панели между лобби, ходами, голосованием и итогами. При входе в комнату показывайте занятые места по флагу `connected` в `rank`.

## 4. Привязка всех механик к интерфейсу

| № | Элемент управления или отображения | Серверная команда и правила |
| --- | --- | --- |
| 1 | Список, карта, правила и кнопка подключения | Строка лобби `[room, map, rules, occupied, capacity]`. Кнопки вызывают `CreateLobby(map, rules)` и `JoinLobby(room)`. Третий вход начинает игру |
| 2 | Построить ферму или лабораторию | `Act("BUILD", cell, kind)`. На своей свободной сухопутной клетке. `0` ферма за 4 золота даёт +2 золота за раунд. `1` лаборатория за 5 золота даёт +1 науку |
| 3 | Выбрать своего юнита и соседнюю клетку | `Act("MOVE", unitId, cell)`. Ортогональный шаг за 1 ОД, холм без дороги за 2. Вода проходима по мосту. Движение занимает свободную или захватывает вражескую территорию |
| 4 | Атаковать соседнюю клетку | `Act("ATTACK", unitId, cell)`. Стоит 2 ОД. Требуется война с владельцем цели. Налётчики враждебны всегда. Урон равен 3 плюс уровень атакующего, минус 1 за холм и минус 1 при действующем ограничении конгресса |
| 5 | Панель дипломатии | `Act("DIPLO", player, relation)`. Мир `0`, война `1`, союз `2`. Война объявляется сразу. Для мира или союза обе стороны выбирают одинаковое отношение. Входящие запросы берутся из `offers` |
| 6 | Улучшить выбранного юнита | `Act("UPGRADE", unitId)`. Металлургия и 5 золота дают уровень 2 и +3 HP |
| 7 | Дерево технологий | `Act("RESEARCH", techId)`. Логистика `0` за 3 науки даёт +1 ОД с будущих ходов. Инженерия `1` за 5 открывает мосты и выравнивание. Металлургия `2` за 6 открывает улучшение. Дерево линейное, изученные узлы определяются по `tech & (1 << techId)` |
| 8 | Поле ввода и журнал чата | `Say(text)`. Показывайте сообщения через `ChatReceived`. Лимит 120 байт UTF-8 и одно сообщение на игрока в секунду. На сервере сохраняются последние 16 сообщений комнаты |
| 9 | Туман войны и видимость союзников | Карта `board` и список `units` содержат только доступную этому клиенту видимость. Союз с нейтральным городом также добавляет его обзор |
| 10 | Уведомление о событиях | В начале раунда может появиться ресурс, разрушиться здание или появиться отряд налётчиков. Если выбранное событие неприменимо, происходит фестиваль. `event` сообщает тип события без координат. Показывайте уведомление один раз при смене раунда |
| 11 | Окно конгресса | `Act("VOTE", 1)` или `Act("VOTE", 0)`. После 2-го раунда и после 4-го в стандартном режиме. Для принятия требуется большинство оставшихся игроков. Срок 15 секунд. Резолюция `1` даёт +2 золота за раунд, `2` уменьшает урон на 1 |
| 12 | Нейтральный город и его стража | `Act("DIPLO", 3, relation)`. При видимом городе мир стоит 2 золота, союз 4. Союз даёт +1 золото за раунд. Для захвата объявите войну, победите стражу и зайдите на город. Захват прекращает все договоры с нейтральным городом. Нейтральная стража и налётчики в начале раунда наносят 2 урона соседнему врагу |
| 13 | Экран итогов | При `phase == 3` отобразите `winner` и `stats` в порядке `rank`. Строка статистики `[player, buildings, kills, technologies, terrainWorks, upgrades]` |
| 14 | Таблица лидеров | `rank` содержит `[player, score, connected, forfeited]`. Очки включают территорию и достижения. При равенстве выше меньший номер места. Покинувшие матч уступают место оставшимся |
| 15 | Дорога, мост, выравнивание | `Act("TERRAIN", cell, kind)`. Дорога `0` за 2 золота снижает цену прохода по холму. Мост `1` за 4 ставится на свободной воде рядом со своим юнитом. Выравнивание `2` за 3 превращает свой холм в равнину. Для моста и выравнивания нужна инженерия |

Добавьте кнопку `Act("END")`. Каждый ход длится до 20 секунд. В начале раунда игрок получает 3 золота и 2 науки плюс доходы от зданий, ресурсов и действующих соглашений. Ресурс на своей клетке даёт +1 золото за раунд. Обычный юнит получает 3 ОД в начале своего хода. Рейтинг начисляет 1 очко за клетку, 3 за построенное здание, 4 за уничтоженного юнита, 5 за технологию и по 2 за работу на местности или улучшение юнита.

## 5. Повтор запросов и разрывы

- Поля команд разделяет `|`, полезная нагрузка ограничена 1024 байтами. Снимки не требуют подтверждения. Запрашивайте `STATE` раз в 0,35 секунды. Для лобби вне комнаты используйте `LIST` примерно раз в секунду.
- В `ACT` и `SAY` используется общая последовательность от 1 отдельно для каждого места. Держите одну команду в ожидании и повторяйте её с тем же номером и тем же исходным `turn`. При `ack == seq` сервер уже обработал запрос, даже если результат содержит ошибку. После отказа новая попытка использует следующий номер и актуальный `turn`.
- `LEAVE` можно повторить до получения ответа `{"type":"left","room":…}`. Сервер подтвердит выход и после удаления пустой комнаты. При тайм-ауте ожидающей команды пример закрывает соединение, поскольку команда могла дойти до сервера.
- `STATE` поддерживает присутствие в комнате. После 12 секунд без запросов место освобождается. Если матч уже начался, игрок выбывает без замены, а оставшиеся продолжают. Последний оставшийся игрок побеждает. IP-транспорт использует текущую криптосессию длительностью до 10 минут. Для нового матча после длительного ожидания откройте свежее подключение.
- Частые отказы действий можно локализовать в UI. `not_your_turn` означает чужой ход или неподходящую фазу, `stale_turn` устаревший ход, `bad_unit` недоступного юнита, `range` недопустимую дистанцию, `blocked` непроходимую клетку, `hidden` клетку в тумане, `prerequisite` недостающую технологию, `gold` и `science` нехватку ресурсов, `ap` нехватку ОД. `guarded` сообщает, что нейтральную стражу ещё предстоит победить, а `neutral_defeated` — что город уже захвачен.

| Назначение | Пакет |
| --- | --- |
| Список | `4X\|LIST` |
| Создание | `4X\|CREATE\|map\|rules\|3` |
| Вход или выход | `4X\|JOIN\|room` или `4X\|LEAVE\|room` |
| Снимок | `4X\|STATE\|room` |
| Игровая команда | `4X\|ACT\|room\|seq\|turn\|action[\|arg…]` |
| Отправка чата | `4X\|SAY\|room\|seq\|hexUtf8` |
| Чтение чата | `4X\|CHAT\|room\|afterId`. Ответ `chat` содержит `room`, `id`, `from`, `hex`. При отсутствии нового сообщения приходит `no_chat` |

## 6. Ручная приёмка Unity

1. Запустите три экземпляра клиента и создайте «Речную долину» со стандартными правилами. Два экземпляра находят комнату через список. После третьего входа каждый видит свой номер и карту с туманом.
2. На первом клиенте постройте лабораторию и передвиньте юнита. На втором дождитесь своего хода. Заключите союз с третьим и проверьте расширение видимости на обоих клиентах. Война должна снова сузить видимость.
3. Передайте сообщение с кириллицей. Проверьте, что у всех троих оно появилось один раз. В конце второго раунда проголосуйте с трёх клиентов и проверьте применение резолюции.
4. Исследуйте инженерию, постройте мост и пройдите через него. Проверьте атаку, металлургию и улучшение. Доведите игру до шестого раунда, сравните экран итогов и рейтинг на всех клиентах.
5. Во второй партии закройте один клиент без команды выхода. Дождитесь прекращения его хода и проверьте, что партия продолжается между двумя оставшимися.

Серверная проверка этого сценария запускается через `ctest -C Release --test-dir build-pr7 -R pr7_strategy_integration --output-on-failure`.
