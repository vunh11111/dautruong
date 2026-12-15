#!/bin/sh
set -eu

: "${ADMIN_PASSWORD:?Set ADMIN_PASSWORD in the Render service environment}"
ADMIN_USER="${ADMIN_USER:-admin}"
ACCOUNT_FILE="${ACCOUNT_FILE:-/var/data/account.txt}"
QUESTIONS_FILE="${QUESTIONS_FILE:-/app/data/questions.txt}"
PORT="${PORT:-10000}"

mkdir -p "$(dirname "$ACCOUNT_FILE")"
if [ ! -s "$ACCOUNT_FILE" ]; then
  /app/bin/server -a "$ACCOUNT_FILE" --mkadmin "$ADMIN_USER" "$ADMIN_PASSWORD"
fi

/app/bin/server -p 5500 -a "$ACCOUNT_FILE" -q "$QUESTIONS_FILE" -l /dev/stderr &
GAME_PID=$!

stop() {
  kill "$GAME_PID" 2>/dev/null || true
  wait "$GAME_PID" 2>/dev/null || true
}
trap stop EXIT INT TERM

cd /app/gateway
node gateway.js --http "$PORT" --server 127.0.0.1:5500
