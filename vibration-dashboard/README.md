# Vibration monitoring: InfluxDB storage and Grafana dashboard

A separate MQTT subscriber. It does not change the node, the WebRTC gateway or the live page.

    mock node or real node -> MQTT broker -> ingest gateway -> InfluxDB -> Grafana

Needs Docker with Compose.

## First start
    cp .env.example .env      # then change both secrets (password needs to be at least 8 characters)

## Mock test (no hardware, no real data)
(You might have to run these commands with sudo)

    docker compose --profile mock up -d --build

Open http://localhost:3000, log in as `admin` with ADMIN_PASSWORD, and open
**Dashboards > Vibration monitoring**. Each 180 s cycle has a warning at 40 s,
an alarm at 110 s and a 10 s outage at 150 s.

    docker compose --profile mock down

## Real data
1. Start your existing MQTT broker. It must listen on the network, not only on 127.0.0.1.
2. Run `docker compose --profile real up -d --build`
3. Start the virtual drone and the node (XIAO or computer version) as usual.
4. In Grafana set **Data source** to `real`.

Stop with `docker compose --profile real down`.
Logs: `docker compose --profile real logs -f gateway`

## Check these against your code
| Topic | Assumed payload |
|---|---|
| `telemetry` | JSON: `state`, `rms`, optional `peak`, `w`, `seq`, `ts` (epoch ms) |
| `state` | same fields, plus `from` (not stored) |
| `status` | `online` / `offline`, as text or in JSON |
| `config` | JSON with `tw` and `ta` |

Unreadable messages are logged as `skipped message`. If the config keys differ, the log
says so and the report's thresholds (13.42 and 19.10) stay in use.

## Keeping real data private
- The database lives in Docker volumes outside this folder; ports are open to this computer only.
- `.gitignore` covers common data files, but check `git status` before every commit.
- Do not commit screenshots, exports or logs made from real data.
- `docker compose --profile mock --profile real down -v` deletes all stored data.

## Limits
- Telemetry is QoS 0: messages sent while the gateway or broker is down are lost.
- The gateway's retry buffer is in memory and is lost if the gateway restarts.
- Changing secrets in `.env` after the first start requires `down -v`.
