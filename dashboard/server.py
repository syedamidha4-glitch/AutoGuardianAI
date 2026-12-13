import json
import sqlite3
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse, parse_qs

import paramiko

BASE = Path(__file__).parent
SETTINGS = json.loads((BASE / "settings.json").read_text())
DB_PATH = BASE / "history.db"
PORT = 8000

state = {"latest": None, "running": False, "scenario": 0, "error": None}
lock = threading.Lock()


def init_db():
    con = sqlite3.connect(DB_PATH)
    con.execute("""CREATE TABLE IF NOT EXISTS readings (
        id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL, scenario INTEGER,
        t INTEGER, temp REAL, batt REAL, fuel_l REAL, fuel_pct REAL,
        temp_status TEXT, batt_status TEXT, fuel_status TEXT,
        cooling_fault INTEGER, sensor_fault INTEGER)""")
    con.commit()
    con.close()


def save_reading(d):
    con = sqlite3.connect(DB_PATH)
    con.execute("INSERT INTO readings (ts, scenario, t, temp, batt, fuel_l, fuel_pct,"
                " temp_status, batt_status, fuel_status, cooling_fault, sensor_fault)"
                " VALUES (?,?,?,?,?,?,?,?,?,?,?,?)",
                (time.time(), d["scenario"], d["t"], d["temp"], d["batt"],
                 d["fuel_l"], d["fuel_pct"], d["temp_status"], d["batt_status"],
                 d["fuel_status"], d["cooling_fault"], d["sensor_fault"]))
    con.commit()
    con.close()


def run_scenario(scenario):
    """Runs the QNX engine in the VM and stores each JSON line it prints."""
    def answer(title, instructions, prompts):
        return [SETTINGS["password"] for _ in prompts]

    transport = None
    try:
        transport = paramiko.Transport((SETTINGS["host"], SETTINGS["port"]))
        transport.start_client()
        transport.auth_interactive(SETTINGS["user"], answer)
        channel = transport.open_session()
        channel.settimeout(60)
        channel.exec_command("/tmp/monitor %d json" % scenario)
        for line in channel.makefile("r"):
            line = line.strip()
            if not line.startswith("{"):
                continue
            data = json.loads(line)
            save_reading(data)
            with lock:
                state["latest"] = data
        channel.close()
    except Exception as exc:
        with lock:
            state["error"] = "Could not run the engine on QNX: %s" % exc
    finally:
        if transport:
            transport.close()
        with lock:
            state["running"] = False


def history(limit=20):
    con = sqlite3.connect(DB_PATH)
    rows = con.execute(
        "SELECT ts, scenario, t, temp_status, batt_status, fuel_status,"
        " cooling_fault, sensor_fault FROM readings"
        " WHERE temp_status!='NORMAL' OR batt_status!='NORMAL'"
        " OR fuel_status!='NORMAL' OR cooling_fault=1 OR sensor_fault=1"
        " ORDER BY id DESC LIMIT ?", (limit,)).fetchall()
    con.close()
    return [dict(ts=r[0], scenario=r[1], t=r[2], temp_status=r[3], batt_status=r[4],
                 fuel_status=r[5], cooling_fault=r[6], sensor_fault=r[7]) for r in rows]


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def send_json(self, obj):
        body = json.dumps(obj).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        url = urlparse(self.path)
        if url.path == "/":
            body = (BASE / "index.html").read_bytes()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)
        elif url.path == "/api/state":
            with lock:
                self.send_json(dict(state))
        elif url.path == "/api/history":
            self.send_json(history())
        elif url.path == "/api/start":
            scenario = int(parse_qs(url.query).get("scenario", ["1"])[0])
            with lock:
                if state["running"]:
                    self.send_json({"ok": False, "msg": "already running"})
                    return
                state.update(running=True, scenario=scenario, error=None, latest=None)
            threading.Thread(target=run_scenario, args=(scenario,), daemon=True).start()
            self.send_json({"ok": True})
        else:
            self.send_response(404)
            self.end_headers()



if __name__ == "__main__":
    init_db()
    print("AutoGuardian AI dashboard: open http://localhost:%d" % PORT)
    ThreadingHTTPServer(("127.0.0.1", PORT), Handler).serve_forever()
    