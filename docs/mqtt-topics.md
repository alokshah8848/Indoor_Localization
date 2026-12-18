# MQTT topics

All topics start with `secureedge/`. Devices authenticate with username = device ID and may
only publish under their own ID (`infra/mosquitto/acl`). Anything else is denied and becomes
an IDS feature.

| Topic | Publisher | Payload |
| --- | --- | --- |
| `secureedge/<kind>/<id>/status` | every device, every 10 s (retained, with last-will `{"online":false}`) | `{"online":true,"ip":"10.42.0.11","rssi":-48,"uptime":120,"heap":180000}` |
| `secureedge/anchor/<id>/peer` | anchor, every 30 s | `{"peers":[{"a":"A2","r":-66.4,"n":120}]}` — RSSI of the other anchors, used for auto-calibration |
| `secureedge/tag/<id>/rssi` | tag, every 1 s | `{"seq":42,"boot":false,"readings":[{"a":"A1","r":-63}],"sig":"<hmac hex>"}` |
| `secureedge/tag/<id>/event` | tag | `{"type":"sos"}` or `{"type":"mandown"}` |
| `secureedge/csi/<id>/presence` | CSI receiver, every 1 s | `{"zone":"room_a","state":"moving","score":0.042,"frames":48}` |
| `secureedge/decoy/<id>/telemetry` | decoy | fake sensor values |
| `secureedge/decoy/<id>/access` | decoy, on any contact | `{"service":"http","src":"10.42.0.66","port":80,"path":"/config","cred":"u:p"}` |
| `secureedge/wids/<id>/event` | WIDS sniffer | `{"type":"deauth_flood","count":57,"window_s":10}` or `{"type":"rogue_ap","ssid":"...","bssid":"..."}` |
| `secureedge/alert` | backend | `{"level":"high","category":"physical","title":"..."}` — buzzer/LED nodes subscribe |

## Signature

`sig = HMAC-SHA256(tag_key, "<id>|<seq>|A1:-63,A2:-70")` with readings in message order and RSSI as
integers. `boot:true` on the first message after power-up resets the replay counter for that tag.
