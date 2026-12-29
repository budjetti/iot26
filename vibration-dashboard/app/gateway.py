"""Ingest gateway: MQTT -> InfluxDB 2.x. Only subscribes; never publishes."""
import json, logging, os, time, urllib.error, urllib.parse, urllib.request
from collections import deque

import paho.mqtt.client as mqtt

LEVELS = {"NORMAL": 0, "WARNING": 1, "ALARM": 2}
PREFIX = os.getenv("TOPIC_PREFIX", "group20/node1")
TAGS = {
    "source": os.getenv("SOURCE", "real"),
    "node": PREFIX.split("/")[-1],
    "run": os.getenv("RUN_ID") or time.strftime("%Y%m%dT%H%M%S"),
}
# Defaults from the report; replaced when a config message is understood.
thresholds = {"tw": 13.42, "ta": 19.10}
queue = deque(maxlen=100_000)  # holds lines while InfluxDB is unreachable
log = logging.getLogger("gateway")


def escape(value):
    return str(value).replace(",", r"\,").replace(" ", r"\ ").replace("=", r"\=")


def line(measurement, fields, ts_ms):
    tags = ",".join(f"{k}={escape(v)}" for k, v in TAGS.items())
    body = ",".join(f"{k}={v}i" if isinstance(v, int) else f"{k}={float(v)}"
                    for k, v in fields.items())
    return f"{measurement},{tags} {body} {ts_ms}"


def parse(kind, payload, now_ms):
    """Return one line-protocol string, or None if nothing should be stored."""
    text = payload.decode("utf-8", "replace").strip()
    try:
        data = json.loads(text)
    except ValueError:
        data = text

    if kind == "status":
        if isinstance(data, dict):
            data = data.get("status", data.get("state", data.get("online")))
        value = str(data).lower()
        if value not in ("online", "offline", "true", "false", "1", "0"):
            raise ValueError(f"unknown status: {text[:80]}")
        return line("node_status", {"online": int(value in ("online", "true", "1"))}, now_ms)

    if not isinstance(data, dict):
        raise ValueError(f"expected a JSON object: {text[:80]}")

    if kind == "config":
        found = False
        for target, names in (("tw", ("tw", "TW", "warning", "t_warning", "warn")),
                              ("ta", ("ta", "TA", "alarm", "t_alarm"))):
            for name in names:
                if name in data:
                    thresholds[target], found = float(data[name]), True
                    break
        if not found:
            log.warning("no thresholds recognised in config, keys: %s", list(data))
        return None

    state = data["state"]
    fields = {"rms": float(data["rms"]),
              "level": LEVELS[state] if isinstance(state, str) else int(state)}
    if "peak" in data:
        fields["peak"] = float(data["peak"])
    for key in ("w", "seq"):
        if key in data:
            fields[key] = int(data[key])
    ts = data.get("ts")
    if isinstance(ts, (int, float)) and ts > 1.5e12:  # plausible epoch ms
        fields["delay_ms"] = float(now_ms - ts)
        ts = int(ts)
    else:
        ts = now_ms
    if kind == "telemetry":
        fields.update(thresholds)
    return line("window" if kind == "telemetry" else "state_change", fields, ts)


def on_connect(client, userdata, flags, reason_code, properties):
    log.info("MQTT connected: %s", reason_code)
    client.subscribe([(f"{PREFIX}/config", 1), (f"{PREFIX}/status", 1),
                      (f"{PREFIX}/state", 1), (f"{PREFIX}/telemetry", 0)])


def on_message(client, userdata, msg):
    try:
        out = parse(msg.topic.rsplit("/", 1)[-1], msg.payload, int(time.time() * 1000))
        if out:
            queue.append(out)
    except (ValueError, KeyError, TypeError) as error:
        log.warning("skipped message on %s: %r", msg.topic, error)


def flush(url, token):
    if not queue:
        return
    batch = [queue.popleft() for _ in range(min(len(queue), 5000))]
    request = urllib.request.Request(
        url, "\n".join(batch).encode(), {"Authorization": f"Token {token}"})
    try:
        urllib.request.urlopen(request, timeout=10).close()
        log.info("stored %d points", len(batch))
    except urllib.error.HTTPError as error:
        if error.code == 400:  # bad data would block the queue for ever
            log.error("InfluxDB rejected a batch: %s", error.read()[:300])
        else:
            queue.extendleft(reversed(batch))
            log.error("InfluxDB error %s, will retry", error.code)
    except OSError as error:
        queue.extendleft(reversed(batch))
        log.warning("InfluxDB unreachable, will retry: %s", error)


def main():
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    query = urllib.parse.urlencode({"org": os.environ["INFLUX_ORG"],
                                    "bucket": os.environ["INFLUX_BUCKET"], "precision": "ms"})
    url = f"{os.environ['INFLUX_URL']}/api/v2/write?{query}"
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.on_connect, client.on_message = on_connect, on_message
    client.connect_async(os.getenv("MQTT_HOST", "localhost"), int(os.getenv("MQTT_PORT") or 1883))
    client.loop_start()
    while True:
        time.sleep(1)
        flush(url, os.environ["INFLUX_TOKEN"])


if __name__ == "__main__":
    main()
