# ПР7: серверный Steam backend и интеграция

Статус 12.12.2026: исходник backend реализован, но Steamworks SDK и App ID
не предоставлены; его сборка и регистрация в Steam **не проверены**.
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
