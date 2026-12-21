# ПР7: серверная сборка и развёртывание

Обновлено 12.12.2026. Ветка feature/dedicated-steam. Изменения серверного
разработчика реализованы в рабочем дереве; коммит/push автоматически не выполнялись.

## Состав

- server/pr7_room.hpp — слоты, дедупликация приказов, выход, передача хода,
  повторный вход и сброс пустой комнаты.
- server/pr7_main.cpp — отдельный dedicated-процесс без Unity, IP/Steam профили,
  heartbeat, timeout, снимки, SIGTERM/SIGINT.
- security — серверные исходники ПР6 восстановлены из локальной feature/encryption;
  низкоуровневый transport/udp_socket не изменён.
- steam/pr7_steam.cpp — настоящий Steamworks backend и C ABI для разработчика Unity.
- steam/pr7_unavailable.cpp — только явный отказ при попытке Steam без SDK.
- deploy — сборка, runtime image и два Compose-профиля.

Прежний server/main.cpp и его комментарии сохранены. Старый server.exe остаётся
отдельным прежним приложением. Для ПР7 использовать **pr7_server**, а не server.
Прежние CMake-комментарии тоже сохранены. Цели ПР7 включаются опцией PR7.

## Подтверждённые проверки

Windows Release: MSVC 19.51, OpenSSL 3.6.5; все 66 CTest-проверок прошли.
Отдельно проверено продолжение ходов единственным оставшимся игроком.
Linux builder: Debian12 x86_64, GCC12, OpenSSL3.0.22; 66 CTest-проверок прошли.
В этих проверках участвуют 63 прежних теста, pr7_room, security_smoke
и pr7_ip_integration. Это не 66 отдельных проверок Steam.

pr7_ip_integration запускает реальный сервер и два UDP-клиента через C ABI ПР6:
движение/AP, препятствие, дубликат, третий клиент, LEAVE, повторный вход,
тайм-аут, сброс пустого матча. При Linux-запуске также проверяется SIGTERM exit0.

Runtime-проверка также выполнена: UID10001, все зависимости ldd найдены,
Windows-клиенты подключились к Linux через опубликованный localhost UDP54000,
RestartCount увеличился до1, после рестарта повторная игра прошла,
штатная остановка завершилась exit0. Это локальный Docker-опыт, не внешняя VM.
Подробный результат сохранён в [server-validation.json](pr7/server-validation.json).

Готовые артефакты (игнорируются Git как локальные сборки):
- artifacts/pr7-windows — exe и необходимые DLL;
- artifacts/pr7-linux — ELF, .so и manifest пакетов;
- artifacts/pr7-linux-image.tar — Docker image для docker load, около32MB;
- artifacts/pr7-linux-build.log — Linux-сборка и 66 тестов.

Image: strategy-server:pr7-ip.
Проверенный image ID: `sha256:67e470da1ce02a1e0a6bcbd639133302bc306aeaac45874a4e92e4722f1924a8`.
В исходной image-метке указан базовый SHA с пометкой worktree,
поскольку эти серверные изменения ещё не закоммичены.

Дополнение 14.12.2026: настоящий Steam backend собран с SDK для Windows/Linux;
66 тестов повторно прошли на обеих платформах. На локальном Linux/Docker стенде
получены callback входа и `[STEAM PUBLISHED]` под App ID480 до остановки контейнера.
Исправлена буферизация C stdout, из-за которой публикация ранее была скрыта до
SIGTERM. Результат: [steam-startup-validation.json](pr7/steam-startup-validation.json).
Два Unity-клиента с сервером на пользовательской VM и фактический relay-маршрут
этими проверками не подтверждены. В локальном тесте SDK сообщал о проблемах SDR.

## Windows: IP-профиль

```powershell
cmake -S . -B build-pr7 -A x64 -DPR7=ON -DPR7_WITH_STEAM=OFF -DOPENSSL_ROOT_DIR="C:/OpenSSL-Win64"
cmake --build build-pr7 --config Release
ctest --test-dir build-pr7 -C Release --output-on-failure
cmake --install build-pr7 --config Release --prefix artifacts/pr7-windows
```

Если каталог уже настроен на конкретный генератор, не менять его между вызовами.
При необходимости явно использовать установленный генератор Visual Studio.
Готовый пакет — artifacts/pr7-windows, включая DLL OpenSSL.

Создать ключ один раз, не перезаписывая уже используемый:

```powershell
python tools/create_server_identity.py --dll build-pr7/Release/game_security.dll --private "$env:LOCALAPPDATA/GameLab/server.key" --public artifacts/server-public.txt
$env:GAME_SERVER_KEY = "$env:LOCALAPPDATA/GameLab/server.key"
.\build-pr7\Release\pr7_server.exe ip
```

Публичный pin передать разработчику клиента. Закрытый файл не публиковать.
Для клиента ПР7 из руководства профиль IP, порт54000 и pin этого сервера.
BEAT/LEAVE отправляются внутри шифрованного контейнера.

## Linux Docker

Базовый образ закреплён по реальному digest:
debian:12-slim@sha256:e67eeead736ff7bbe258ef088bff683635c561b1fcfefad0806c1df4ab49ce0e.
Runtime содержит пакет /app, libssl3 и libstdc++6; исходники и компилятор остаются
в builder. Запуск UID10001, read_only, /tmp tmpfs, no-new-privileges, cap_drop ALL.

```powershell
docker build -f deploy/Dockerfile --build-arg SOURCE_REVISION=<SHA> -t strategy-server:pr7-ip .
python tools/pr7_runtime_test.py --image strategy-server:pr7-ip --crypto build-pr7/Release/game_security.dll
```

В первой команде заменить <SHA> реальным идентификатором; при незакоммиченных
правках добавить пометку worktree. В PowerShell строку с угловыми скобками
нельзя выполнять буквально. Проверка runtime создаёт собственный контейнер,
временную ключевую пару, использует localhost54000 и удаляет только свой контейнер.
На хосте порт54000 должен быть свободен. Она проверяет два клиента через Docker
port publishing, restart и повторную игру, non-root и graceful stop.

Обычный Compose:

```powershell
Copy-Item deploy/.env.example deploy/.env
New-Item -ItemType Directory -Force deploy/secrets
```

Поместить существующий закрытый ключ в deploy/secrets/server.key. В Linux
предоставить чтение UID10001, например владелец10001 и mode0400. Не использовать
chmod777. Затем:

```powershell
docker compose --env-file deploy/.env -f deploy/compose.yaml build
docker compose --env-file deploy/.env -f deploy/compose.yaml up -d
docker compose --env-file deploy/.env -f deploy/compose.yaml logs --tail 100 -f
docker compose --env-file deploy/.env -f deploy/compose.yaml stop
```

Не перезаписывать .env при повторном запуске. Пример не содержит действительного App ID
или секретов. У Docker-администратора есть доступ к environment контейнера;
не публиковать inspect/config с GSLT.

## Перенос на VM

```bash
docker save strategy-server:pr7-ip -o pr7-ip.tar
scp pr7-ip.tar user@VM:/home/user/
# На VM:
docker load -i /home/user/pr7-ip.tar
docker tag strategy-server:pr7-ip strategy-server:pr7
docker compose --env-file deploy/.env -f deploy/compose.yaml up -d --no-build
```

user/VM заменить своими значениями. Compose, .env и ключ передаются отдельно
по разрешённому защищённому каналу с сохранением относительных путей.
VM x86_64 Linux должна иметь Docker, но ей не нужны SDK и компилятор.
Перенос готового image фиксирует артефакт; digest базы не фиксирует apt-репозиторий
для всех будущих rebuild. В пакете есть build-packages.txt и source-revision.txt.

## Порты и firewall

| Профиль | Порт | Смысл |
|---|---|---|
| IP | UDP54000 | Зашифрованный игровой обмен |
| Steam | UDP27016 | Query/server browser |
| Steam | virtual port0 | Логический порт P2P, не порт VM |
| Администрирование | TCP22 | Только разрешённые административные адреса/VPN |

EXPOSE не публикует порт; используются ports в Compose. Query в IP-профиле
не слушается. Steam override добавляет27016; inherited54000 можно закрыть
в cloud firewall после проверки, поскольку Steam transport использует P2P.
При legacy SDK проверить порт8766 и исходящие требования Steam по фактической версии.
Проверять cloud firewall, host forwarding/NAT и Docker, а не только UFW.
Если origin ранее ограничен Cloudflare, не открывать его всем: использовать
отдельный стенд либо узкие разрешения тестовых адресов.

## Crash/restart

restart=unless-stopped. SIGTERM/SIGINT закрывают сервер штатно; процесс возвращает0.
Диагностическая переменная PR7_ENABLE_CRASH_TEST=1 позволяет локальным созданием
/tmp/pr7-crash-request вызвать exit42. После теста выключить и пересоздать контейнер.
Это не сетевой endpoint. Рабочий матч после crash не восстанавливается.
Наличие running не подтверждает игровую доступность: нужен новый вход клиентов.

## Передача разработчику клиента

steam/pr7_steam.h определяет C ABI, совместимый с ранее описанным Pr7SteamService.
Собрать native DLL со Steam SDK, передать pr7_steam.dll и steam_api64.dll.
Не подключать второй владелец SteamAPI в том же Unity-процессе.
Состояние4 — transport Connected; InGame только после WORLD_STATE.
Для IP восстановленные исходники ПР6 используют прежний формат SG.
Смена слота/сессии требует очистки pending, revision и inputId на клиенте.

## Ограничения

Сессия IP ограничена10 минутами; rekey не реализован. BEAT раз в секунду,
освобождение игрового слота через6 секунд. Новый игрок принимает существующего
юнита свободного слота, а не доказанную личность прежнего участника. Пустая
комната сбрасывается. Нет постоянного хранения партии и Steam auth tickets.
Лабораторный стенд репликации ПР5 сохранён отдельно; snapshots Match идут100мс.
Сервер отклоняет невалидные действия в prediction::Apply; клиентскому миру не доверяет.
