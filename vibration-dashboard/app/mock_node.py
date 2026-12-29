"""Synthetic sensor node. All values are random; nothing comes from real flights."""
import json, math, os, random, time

import paho.mqtt.client as mqtt

PREFIX = os.getenv("TOPIC_PREFIX", "mock/node1")
TW, TA, HYSTERESIS = 13.42, 19.10, 1.89
NAMES = ("NORMAL", "WARNING", "ALARM")
rng = random.Random(20)


def next_state(rms, previous):
    up = (rms > TW) + (rms > TA)
    low = (rms > TW - HYSTERESIS) + (rms > TA - HYSTERESIS)
    return max(up, min(low, previous))


def main():
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.will_set(f"{PREFIX}/status", "offline", qos=1, retain=True)

    def on_connect(c, *_):
        c.publish(f"{PREFIX}/status", "online", qos=1, retain=True)
        c.publish(f"{PREFIX}/config", json.dumps({"tw": TW, "ta": TA}), qos=1, retain=True)

    client.on_connect = on_connect
    while True:
        try:
            client.connect(os.getenv("MQTT_HOST", "localhost"), int(os.getenv("MQTT_PORT", "1883")))
            break
        except OSError:
            time.sleep(2)
    client.loop_start()

    state, seq, k = 0, 0, 0
    while True:
        phase = k % 180
        base = 8 + 2 * math.sin(k / 11)
        if 40 <= phase < 55:
            base = 15      # warning episode
        elif 110 <= phase < 118:
            base = 21      # alarm episode
        rms = max(0.2, rng.gauss(base, 0.7))
        previous, state = state, next_state(rms, state)
        message = {"w": k, "state": NAMES[state], "rms": round(rms, 2),
                   "peak": round(rms * rng.uniform(2.5, 3.5), 3),
                   "ts": int(time.time() * 1000)}
        if state != previous:
            seq += 1
            client.publish(f"{PREFIX}/state",
                           json.dumps({**message, "from": NAMES[previous], "seq": seq}), qos=1)
        offline = 150 <= phase < 160  # simulated outage, telemetry is lost
        if phase in (150, 160):
            client.publish(f"{PREFIX}/status", "offline" if offline else "online", qos=1, retain=True)
        if not offline:
            seq += 1
            client.publish(f"{PREFIX}/telemetry", json.dumps({**message, "seq": seq}))
        k += 1
        time.sleep(float(os.getenv("INTERVAL", "1")))


if __name__ == "__main__":
    main()
