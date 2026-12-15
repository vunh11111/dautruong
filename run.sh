#!/usr/bin/env bash
# Build rồi chạy server C + gateway web. Ctrl+C để dừng cả hai.
set -e
cd "$(dirname "$0")"
make -s
[ -d gateway/node_modules ] || (cd gateway && npm install --no-audit --no-fund)
./bin/server "$@" &
SRV=$!
sleep 0.5
(cd gateway && node gateway.js) &
GW=$!
trap 'kill $SRV $GW 2>/dev/null' INT TERM EXIT
echo "Web: http://localhost:8080   |   CLI: ./bin/client   |   Admin mặc định: admin / admin123"
wait
