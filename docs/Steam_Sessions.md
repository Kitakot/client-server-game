# ПР7: серверный Steam backend и интеграция

Статус 14.12.2026: backend собран с Steamworks SDK для Windows и Linux.
На локальном Linux/Docker стенде получен callback регистрации Steam под App ID480.
Воспроизведена и исправлена буферизация сообщения о публикации в Docker.
Добавлен поиск избранного Steam для серверов, сохранённых по известному query-адресу.
Обнаружение/игру двух Unity-клиентов с сервером на пользовательской VM и
фактический маршрут Steam Sockets требуется проверять отдельно.
Успешные IP/Docker тесты не являются проверкой Steam.

## Сборка

Локально положить разрешённый SDK в third_party/steamworks/sdk:
public/steam/steam_api.h и redistributable_bin/win64 либо linux64.
SDK и токены игнорируются Git. Версию SDK записать в отчёт.

```powershell
cmake -S . -B build-pr7-steam -A x64 -DPR7=ON -DPR7_WITH_STEAM=ON -DSTEAM_SDK_ROOT="D:/SDK/steamworks/sdk" -DOPENSSL_ROOT_DIR="C:/OpenSSL-Win64"
cmake --build build-pr7-steam --config Release
```

Без SDK конфигурация PR7_WITH_STEAM=ON завершается ошибкой. При OFF нет
фиктивного поиска/регистрации: p7_init возвращает явное unavailable.
Старый server.exe не используется для этого backend.

Linux: SDK по тому же пути build context, runtime steamclient.so из разрешённой
поставки SteamCMD в third_party/steam-runtime/linux64. Он монтируется read-only
в /home/game/.steam/sdk64. Проверить ldd и дополнительные библиотеки поставки.

В закрытой deploy/.env указать реальный APP_ID, PROJECT_TAG, BUILD_ID,
при необходимости STEAM_GSLT, STEAM_PRODUCT и STEAM_MOD_DIR согласно настройкам
приложения. Умолчания product/moddir — client-server-game, версия —1.0.0.0.
Для другой серверной версии изменить InitServer и пересобрать.
App ID480 допускается только по согласованию и не гарантирует работу backend.

```powershell
docker compose --env-file deploy/.env -f deploy/compose.yaml -f deploy/compose.steam.yaml build
docker compose --env-file deploy/.env -f deploy/compose.yaml -f deploy/compose.steam.yaml up -d
docker compose --env-file deploy/.env -f deploy/compose.yaml -f deploy/compose.steam.yaml logs -f
```

Steam runtime может предъявлять дополнительные требования к writable HOME
и shared libraries. Предоставить только фактически нужные каталоги/зависимости,
не отключать non-root и ограничения целиком. Сохранить результат реального запуска.

## Жизненный цикл

Сервер: Init → LogOn/LogOnAnonymous → SteamServersConnected callback → BLoggedOn
→ CreateListenSocketP2P(0) → метаданные → advertisement → Published.
Ошибки логина/отключения записываются с EResult; процесс завершится с ошибкой,
после чего Docker сможет повторить запуск и регистрацию.
Штатная остановка: закрыть connections/listen → advertisement off → LogOff → Shutdown.
READY означает готовность процесса; STEAM PUBLISHED — завершение серверного этапа.
Кеши master server могут обновляться с задержкой даже после штатного LogOff.

Клиентский C ABI предоставлен серверным разработчиком, Unity UI должен быть
реализован клиентским участником. Последовательность:
Init → p7_search → callbacks → Results → p7_join(index) → ConnectP2P → Connected
→ игровой HELLO → WORLD_STATE → InGame → Leave → повторный Search.
Это dedicated registration, не Steam Lobby/presence и не полноценный matchmaking.

## Метаданные и вместимость

Rules: PROJECT_TAG, BUILD_ID, GAME_MODE=TurnBased. Карта Grid6x6, максимум2.
Gametags: project,build,players=N. Поиск App ID и затем точная проверка
тегов на клиенте. Наш players не заменяется backend m_nPlayers без auth API.
Наличие свободного места в результатах не резервирует слот: при Join проверка повторяется.

## Асинхронность

CCallbackManual регистрируется один раз на runtime. Server callbacks имеют
gameserver flag. Search использует ISteamMatchmakingServerListResponse.
CancelQuery/ReleaseRequest вызываются после callback либо при отмене.
Поздние события сверяются с актуальными request/connection handles.
Search/Join имеют лимит20 секунд; серверный login —60 секунд.
UI отдельно ограничивает ожидание первого игрового снимка.

## Поиск и игра в локальной сети

В сцене `Assets/Scenes/Pr7Session.unity` включить `Steam Profile`.
Для двух клиентов использовать две машины в одной локальной сети и два
Steam-аккаунта. Steam должен работать на обеих машинах; App ID (на текущем
учебном стенде 480), `Project Tag` и `Build Id` должны совпадать с сервером.
В разработке положить `steam_appid.txt` в рабочий каталог клиента.

1. Запустить существующий `pr7_server.exe steam` и дождаться `[STEAM PUBLISHED]`.
2. На клиенте открыть `Pr7Session`, нажать Play и `Find LAN sessions`.
3. Дождаться `ResultsReady`; в диагностике должен быть `type=lan`.
4. Выбрать `Join Strategy PR7`, дождаться `InGame` и `[JOIN]` в журнале сервера.
5. Подключить второго клиента и проверить игровые команды, Leave и повторный поиск.

Кнопка LAN вызывает `p7_search_lan` → `RequestLANServerList`, поэтому обнаружение
не зависит от интернет-списка Steam и проброса порта на маршрутизаторе.
Сохраняются существующие проверки тегов, SteamID, вместимости и занятости.
Подключение найденного сервера по-прежнему выполняется через `ConnectP2P`
по SteamID, а не через диагностический IP/AES-профиль. Авторизация Steam и
Steam Sockets остаются необходимыми; LAN-поиск не превращает клиент в офлайн-режим.
Адрес сервера вручную вводить не нужно.

`Find Internet sessions` сохраняет прежний интернет-поиск. Оба режима используют
общий список результатов, таймаут, отмену и очистку предыдущего запроса.
Одновременный запуск двух поисков блокируется. Добавление сервера в Favorites
само по себе не является LAN-обнаружением: если избранное отвечает, а LAN пуст,
проверить локальное обнаружение, сетевой профиль/firewall и изоляцию Wi-Fi клиентов.
Локальная игра не заменяет требуемую заданием проверку внешней Linux VM.

Новая DLL собирается в `build-pr7-diagnostics/Release/pr7_steam.dll`.
После закрытия Unity скопировать её в `unity-client/Assets/Plugins/x86_64`
командой из раздела диагностики ниже. Остановка Play не выгружает native plugin.

## Сервер виден в избранном Steam, но отсутствует в Unity

Список «Избранное» Steam, LAN-обнаружение и Internet-список — разные запросы.
Ответ сервера на сохранённый IP не означает, что широковещательный LAN-поиск
найдёт его, особенно при VPN-адаптерах и виртуальной машине.

В клиент добавлена кнопка **Find favorite sessions**. Она вызывает
`p7_search_favorites` → `RequestFavoritesServerList` с фактическим App ID клиента.
Это использует известный query-адрес из избранного текущего Steam-пользователя,
а подключение по-прежнему выполняется через SteamID и `ConnectP2P`.
Используются те же проверки тегов, SteamID, количества игроков и тот же
жизненный цикл запроса с отменой и тайм-аутом. Приватный сервер не переводится
автоматически в общий Internet-список.

На каждом ноутбуке:

1. В Steam → «Игровые серверы» → «Избранное» сохранить текущий адрес VM
   с query-портом, например `10.213.124.87:27016` (адрес может измениться).
2. Убедиться, что запись отвечает и относится к App ID 480.
3. Обновить клиентскую native-DLL и C#-скрипты; для standalone пересобрать клиент.
4. Запустить Steam и клиент под одним пользователем ОС, согласовать App ID,
   `Project Tag=team07` и `Build Id=pr7-v1`.
5. Нажать **Find favorite sessions**. В диагностике ожидается `type=favorites`.
6. Выбрать актуальную запись `Strategy PR7`, сверить SteamID с сервером,
   нажать Join и дождаться `InGame`.

Списки избранного принадлежат конкретным аккаунтам; добавление на одном ноутбуке
не заменяет проверку избранного второго пользователя. Если `type=favorites`
даёт нулевой список, проверить фактический App ID в `BEGIN`, принадлежность
сохранённой записи этому приложению и используемый аккаунт. Если запись отвечает,
но не принимается, смотреть `REJECT reason=...` для её SteamID.

Новая DLL после сборки находится в `build-pr7-diagnostics/Release/pr7_steam.dll`.
Полностью закрыть Unity перед копированием. На втором ноутбуке использовать
обновлённую сборку целиком. Уже работающий Linux-сервер для этой клиентской
возможности пересобирать не требуется.

## Диагностика поиска в Unity

После нажатия `Find favorite sessions`, `Find LAN sessions` или `Find Internet sessions` краткая сводка отображается в Game,
а строки с префиксом `[STEAM SEARCH]` поступают в Unity Console и Player.log.
Фильтр совместимости сохраняется: диагностика объясняет каждое решение,
не добавляя несовместимые серверы в результаты.

- `BEGIN`: фактический `SteamUtils()->GetAppID()`, тип запроса `lan` или `internet`,
  ожидаемый префикс тегов и максимум игроков. Избранное запрашивается отдельной кнопкой с типом `favorites`.
- `ACCEPT`: запись прошла существующие проверки.
- `REJECT reason=...`: запись получена, но отклонена. Лог содержит индекс,
  имя, App ID записи, SteamID, успешность ответа, query/game адреса,
  фактические теги, карту, Steam-счётчик игроков и максимальную вместимость.
- `NO_RESPONSE`: запись присутствует в запросе Steam, но не ответила на query.
- `COMPLETE`: итог и точное имя/число `EMatchMakingServerResponse`.
- `CANCEL` / `TIMEOUT`: поиск прерван; счётчики отражают неполный результат.

Счётчики относятся к текущему запросу и сбрасываются при новом поиске:

| Поле | Значение |
| --- | --- |
| `listed` | `GetServerCount` запроса Steam; `-1` — ещё не прочитан |
| `responded` | Число callbacks `ServerResponded` |
| `failed` | Число callbacks `ServerFailedToRespond` |
| `accepted` | Число записей, добавленных в совместимые результаты |
| `rejected` | Число ответов, отклонённых фильтром, дедупликацией или лимитом |
| `logsDropped` | Число вытесненных подробных строк при переполнении очереди |

При нормальном завершении `listed=0` означает отсутствие записей в ответе
Steam. `listed>0`, `responded=0`, `failed>0` указывает на отсутствие query-ответов.
`responded>0`, `accepted=0` означает отклонение всех ответивших записей;
искать причину в `REJECT`, например `tags_prefix_mismatch`, `invalid_steam_id`,
`invalid_players_tag` или `max_players_mismatch`.
Это глобальные счётчики запроса: принадлежность конкретной записи нашему серверу
проверять по имени, адресу и SteamID из `[STEAM PUBLISHED]`.

Пример отклонения:

```text
[STEAM SEARCH] REJECT reason=tags_prefix_mismatch index=0 name="Strategy PR7" ... tags="other,pr7-v1,players=0" ...
```

Очередь ограничена 1024 строками, Unity извлекает до 256 за кадр. Если
`logsDropped>0`, ранние подробности могли быть потеряны; итоговые счётчики точны.
Для полного журнала дождаться опустошения очереди перед следующим поиском.
Публичные метаданные серверов выводятся без GSLT и приватных ключей.

Экспортированы `p7_search_summary(out, cap)` и `p7_search_log(out, cap)`.
Вторая функция извлекает одну UTF-8 строку, возвращает `0` при пустой очереди
и `-1` при недостаточном буфере, сохраняя строку для повторного чтения.

Для установки обновлённой DLL полностью закрыть Unity: остановка Play не
выгружает native plugin. Из корня репозитория после сборки:

```powershell
Copy-Item .\build-pr7-diagnostics\Release\pr7_steam.dll .\unity-client\Assets\Plugins\x86_64\pr7_steam.dll -Force
```

Снова открыть проект и сцену `Pr7Session`. Если DLL старая, клиент покажет
сообщение `Steam diagnostics API missing` с инструкцией по замене.

## Диагностика запуска dedicated-сервера

`[READY]` означает вход в игровой цикл, а не успешную регистрацию Steam.
`Restarts=0` и `ExitCode=0` при `Status=running` также не доказывают регистрацию.
DNS-ответ внутри контейнера подтверждает только разрешение имён, не соединение
с серверами Steam.

При `PR7_STEAM_TRACE=1` backend печатает пары `[STEAM CALL] begin NAME` / `end NAME` для инициализации,
первого приёма сообщений, публикации и очистки. В ожидании логина раз в пять
секунд выводятся `[STEAM LOGIN] callback=... loggedOn=... remaining=...` и
отметки обработки callbacks. Последний `begin` без соответствующего `end`
помогает определить блокирующий вызов. Для несэмплируемых повторных вызовов
по одному журналу нельзя установить точную точку блокировки.

`[STEAM CALLBACK] SteamServersConnected` подтверждает получение callback логина.
Ошибки логина/отключения печатаются с `EResult`; значение GSLT не выводится.
Таймаут и ошибки печатаются до очистки: если `Shutdown` блокируется, сообщение
об исходной ошибке уже доступно в журнале. Это диагностика, не watchdog:
заблокированный вызов SDK может задержать саму проверку 60-секундного таймаута.

Для dedicated-профиля NetworkingUtils запрашивается через server accessor SDK;
клиентский профиль сохраняет обычный `SteamNetworkingUtils()`.
Предупреждения сетевого SDK получают префикс `[STEAM NET ...]`.

На локальном Linux/Docker стенде воспроизведена задержка `[STEAM PUBLISHED]`
из-за буферизации `fprintf(stdout, ...)`: до исправления строка появлялась при
SIGTERM, хотя callback логина и включение объявления уже произошли. Dedicated
main теперь отключает буферизацию stdout до инициализации SDK, а native backend
явно вызывает `fflush(stdout)` после `PUBLISHED` и `ROUTE`. Повторный запуск
должен показывать публикацию в `docker logs` до остановки контейнера.

Проверять запуск по `[STEAM PUBLISHED]`, затем реальному подключению клиента.
Сохранённые IP-тесты и успешная компиляция Steam backend не заменяют эту проверку.

## Безопасность и маршрут

Steam профиль использует ISteamNetworkingSockets, IP профиль — AES ПР6.
Нет автоматического plaintext fallback. Дополнительная обработка auth tickets,
пользовательской авторизации/VAC этим backend не реализована.
GetDetailedConnectionStatus печатается при Connected; p7_details доступен клиенту.
Сохранить оба конца, тип адреса и доступные признаки фактического маршрута.
Пока реальный стенд не проверен: «Steam Sockets и relay не проверены».
После успешной игры без доказательства маршрута: «Steam Sockets работает;
использование relay экспериментально не подтверждено».

## Необходимые внешние проверки

- Два аккаунта/две машины видят совместимую запись и играют.
- Неверный build/project не входит в список; пустой список — корректный результат.
- Full/gone/timeout/cancel не оставляют зависших операций.
- Три Leave/Find/Join без перезапуска клиента.
- Выход одного не завершает сервер и партию оставшегося.
- Crash/restart даёт новую регистрацию и рабочий повторный вход.
- SIGTERM штатно завершает владельца сессии.

Фактические результаты, SDK/App ID, версии, скриншоты и логи заполнить после
получения доступа. Не публиковать GSLT, private key и environment с секретами.

Официальные интерфейсы:
[GameServer](https://partner.steamgames.com/doc/api/ISteamGameServer),
[server browser](https://partner.steamgames.com/doc/api/ISteamMatchmakingServers),
[Networking Sockets](https://partner.steamgames.com/doc/api/ISteamNetworkingSockets).
