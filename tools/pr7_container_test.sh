#!/usr/bin/env bash
set -euo pipefail
dc(){ docker compose --env-file deploy/.env -f deploy/compose.yaml "$@"; }
dc up -d --no-build
cid=$(dc ps -q game)
test -n "$cid"
for i in $(seq 1 30); do
  if docker logs "$cid" 2>&1 | grep -q '\[READY\]'; then break; fi
  sleep 1
done
docker logs "$cid" 2>&1 | grep -q '\[READY\]'
test "$(docker inspect -f '{{.Config.User}}' "$cid")" = '10001:10001'
before=$(docker inspect -f '{{.RestartCount}}' "$cid")
# В тестовой .env заранее задать PR7_ENABLE_CRASH_TEST=1 и пересоздать контейнер.
docker exec "$cid" /bin/sh -c 'test "$PR7_ENABLE_CRASH_TEST" = 1'
# Процесс сам аварийно выходит42. Docker не считает это ручной остановкой.
docker exec "$cid" /bin/sh -c 'touch /tmp/pr7-crash-request' 
for i in $(seq 1 30); do
  after=$(docker inspect -f '{{.RestartCount}}' "$cid")
  running=$(docker inspect -f '{{.State.Running}}' "$cid")
  if test "$after" -gt "$before" && test "$running" = true; then break; fi
  sleep 1
done
test "$after" -gt "$before"
test "$running" = true
dc stop
test "$(docker inspect -f '{{.State.ExitCode}}' "$cid")" = 0
docker logs "$cid" 2>&1 | grep -q '\[STOP\]'
printf '%s\n' 'PASS: non-root, process crash recovery, graceful stop'
