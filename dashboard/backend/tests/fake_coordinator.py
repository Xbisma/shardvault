"""A stand-in for the C++ coordinator: a TCP server speaking the bridge protocol with canned state.

Every request is handled in its own task, so a slow `put` does not delay a `snapshot`
(replies come back out of order, like the real coordinator serving quick ops during an upload).
"""
import asyncio
import json
import os
import threading


def canned_snapshot() -> dict:
    nodes = [
        {"rank": r, "zone": "ABC"[(r - 1) // 2], "state": "alive", "heartbeat_age": 0.4, "chunks": 0,
         "mb": 0.0, "crashed": False, "power_off": False}
        for r in range(1, 7)
    ]
    return {
        "time": 12.5, "wall": 1_800_000_000.0, "precopy": True, "lead": 30.0, "nodes": nodes,
        "zones": [{"zone": z, "powered": True, "lead_window": False, "cut": None} for z in "ABC"],
        "cuts": [],
        "health": {"nodes_up": 6, "nodes_staying": 6, "desired_copies": 3,
                   "histogram": {"full": 0, "two": 0, "one": 0, "zero": 0},
                   "repairs": {"in_flight": 0, "done": 0, "failed": 0}, "below_target": 0,
                   "protection": {"state": "idle", "seconds": None, "unprotected": 0},
                   "precopied": {"copies": 0, "mb": 0.0}, "trimmed": 0,
                   "chunk_seconds": {"below_full": 0.0, "at_risk": 0.0, "unavailable": 0.0},
                   "last_recovery": None},
        "counts": {"files": 0, "chunks": 0}, "last_event_id": 0,
    }


class FakeCoordinator:
    def __init__(self, port: int = 0):
        self.port = port
        self.requests: list[dict] = []
        self.files: dict[str, bytes] = {}
        self.cuts: list[dict] = []
        self.put_delay = 0.0
        self.state = canned_snapshot()
        self._loop: asyncio.AbstractEventLoop | None = None
        self._server: asyncio.AbstractServer | None = None
        self._thread: threading.Thread | None = None
        self._writers: set = set()
        self._ready = threading.Event()

    # ---- lifecycle (runs the server on its own thread and loop)
    def start(self) -> "FakeCoordinator":
        self._ready.clear()
        self._thread = threading.Thread(target=self._run, daemon=True)
        self._thread.start()
        assert self._ready.wait(5), "fake coordinator did not start"
        return self

    def _run(self) -> None:
        self._loop = asyncio.new_event_loop()
        asyncio.set_event_loop(self._loop)
        self._server = self._loop.run_until_complete(asyncio.start_server(self._client, "127.0.0.1", self.port))
        self.port = self._server.sockets[0].getsockname()[1]
        self._ready.set()
        self._loop.run_forever()

    def stop(self) -> None:
        """Closes the listener and every connection, like a coordinator that went away."""
        if self._loop is None or not self._loop.is_running():
            return  # already stopped
        async def shut():
            self._server.close()
            for w in list(self._writers):
                w.close()
            await self._server.wait_closed()
        asyncio.run_coroutine_threadsafe(shut(), self._loop).result(5)
        self._loop.call_soon_threadsafe(self._loop.stop)
        self._thread.join(5)

    # ---- protocol
    async def _client(self, reader, writer):
        self._writers.add(writer)
        try:
            while line := await reader.readline():
                try:
                    msg = json.loads(line)
                except ValueError:
                    writer.write(b'{"id":null,"ok":false,"error":"malformed JSON request"}\n')
                    continue
                asyncio.create_task(self._handle(msg, writer))
        except ConnectionError:
            pass
        finally:
            self._writers.discard(writer)
            writer.close()

    async def _handle(self, msg: dict, writer) -> None:
        self.requests.append(msg)
        if msg.get("op") == "put" and self.put_delay:
            await asyncio.sleep(self.put_delay)
        try:
            body = self.op(msg)
        except KeyError as e:
            body = {"ok": False, "error": f"bad request: missing {e}", "code": "bad_request"}
        body["id"] = msg.get("id")
        try:
            writer.write((json.dumps(body) + "\n").encode())
            await writer.drain()
        except ConnectionError:
            pass

    def err(self, text: str, code: str = "bad_request") -> dict:
        return {"ok": False, "error": text, "code": code}

    def op(self, m: dict) -> dict:
        op = m["op"]
        if op == "snapshot":
            return {"ok": True, **self.state, "cuts": self.cuts,
                    "counts": {"files": len(self.files), "chunks": 0}}
        if op == "files":
            return {"ok": True, "files": [{"name": n, "size": len(b), "chunks": 1, "version": 1}
                                          for n, b in self.files.items()]}
        if op == "events":
            return {"ok": True, "events": [{"id": 1, "time": 1.0, "event": "coordinator_start", "node": -1, "detail": ""}
                                           ][: 1 if m.get("since", 0) < 1 else 0]}
        if op == "put":
            with open(m["path"], "rb") as f:
                self.files[m["name"]] = f.read()
            n = len(self.files[m["name"]])
            return {"ok": True, "name": m["name"], "size": n, "chunks": 1, "version": 1, "seconds": 0.01, "mb_per_s": 1.0}
        if op == "get":
            if m["name"] not in self.files:
                return self.err(f"no such file '{m['name']}'", "not_found")
            with open(m["out"], "wb") as f:
                f.write(self.files[m["name"]])
            return {"ok": True, "size": len(self.files[m["name"]]), "seconds": 0.01,
                    "bad_replicas": 0, "timeouts": 0, "degraded": 0}
        if op == "delete":
            if self.files.pop(m["name"], None) is None:
                return self.err(f"no such file '{m['name']}'", "not_found")
            return {"ok": True, "chunks_freed": 1}
        if op in ("crash", "restore"):
            if not 1 <= m["rank"] <= 6:
                return self.err("rank must be between 1 and 6")
            self.state["nodes"][m["rank"] - 1]["state"] = "dead" if op == "crash" else "alive"
            return {"ok": True}
        if op == "cut_add":
            cid = len(self.cuts) + 1
            self.cuts.append({"id": cid, "zone": m["zone"], "duration": m["duration_s"], "status": "scheduled",
                              "starts_in": m.get("in_s", 99.0), "ends_in": 99.0, "lead_starts_in": 0.0, "start": 0.0})
            return {"ok": True, "cut_id": cid}
        if op == "cut_remove":
            before = len(self.cuts)
            self.cuts = [c for c in self.cuts if c["id"] != m["cut_id"]]
            return {"ok": True} if len(self.cuts) < before else self.err(f"no cut with id {m['cut_id']}", "not_found")
        if op == "power":
            return {"ok": True}
        if op == "precopy":
            self.state["precopy"] = m["on"]
            return {"ok": True, "precopy": m["on"]}
        if op == "lead":
            self.state["lead"] = m["seconds"]
            return {"ok": True, "lead": m["seconds"]}
        if op == "shutdown":
            return {"ok": True}
        return self.err(f"unknown op '{op}'")
