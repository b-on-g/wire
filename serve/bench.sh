#!/bin/sh
set -e

binary=${1:-wire/serve/-/native}
port=${2:-18990}
total=${TOTAL:-100000}
clients=${CLIENTS:-64}

fifo=$( mktemp -u )
mkfifo "$fifo"
"$binary" < "$fifo" > /dev/null 2>&1 &
server=$!
exec 3> "$fifo"
rm "$fifo"
trap 'kill $server 2>/dev/null || true' EXIT
echo "$port" >&3
sleep 0.5

for scenario in "GET /free" "POST /order/x"; do
	set -- $scenario
	if [ "$1" = POST ]; then extra="-m POST -d 1"; else extra=""; fi
	hey -n "$total" -c "$clients" $HEY $extra "http://127.0.0.1:$port$2" | awk -v name="$scenario" '
		/Requests\/sec/ { rps = $2 }
		/ 99%/ { p99 = $3 }
		/\[200\]/ { ok = $2 }
		END { printf "%-14s %10.0f rps  p99 %s s  200: %s\n", name, rps, p99, ok }
	'
done
