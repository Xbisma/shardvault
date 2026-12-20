"""Client of the coordinator's TCP bridge: newline-delimited JSON, see docs/protocol.md section 2.

One persistent connection. Every request has an id, a reader task matches replies to waiting
callers by that id, so slow requests (put/get) do not block quick ones (snapshot) and replies
may come back in any order. A lost connection is re-opened by the next call.
"""
import asyncio
import json
import time
from typing import Any


class BridgeUnavailable(Exception):
    """The coordinator cannot be reached (not running, restarted, connection lost)."""


class BridgeError(Exception):
    """The coordinator answered `ok: false`."""

    def __init__(self, message: str, code: str = "bad_request"):
        super().__init__(message)
        self.message = message
        self.code = code  # "bad_request" or "not_found"


class BridgeClient:
    def __init__(self, host: str, port: int):
        self.host, self.port = host, port
        self._reader: asyncio.StreamReader | None = None
        self._writer: asyncio.StreamWriter | None = None
        self._reader_task: asyncio.Task | None = None
        self._pending: dict[int, asyncio.Future] = {}
        self._next_id = 1
        self._connect_lock = asyncio.Lock()
        self._last_fail = -10.0  # monotonic time of the last failed connect

    @property
    def connected(self) -> bool:
        return self._writer is not None and not self._writer.is_closing()

    async def _ensure(self) -> None:
        if self.connected:
            return
        async with self._connect_lock:
            if self.connected:
                return
            # Windows takes about 2 s to refuse a connection: while the coordinator is down, fail
            # fast for a second instead of making every dashboard poll wait for it.
            if time.monotonic() - self._last_fail < 1.0:
                raise BridgeUnavailable(f"coordinator not reachable at {self.host}:{self.port}")
            try:
                reader, writer = await asyncio.wait_for(
                    asyncio.open_connection(self.host, self.port, limit=8 * 1024 * 1024), timeout=2.0
                )
            except (OSError, asyncio.TimeoutError) as e:
                self._last_fail = time.monotonic()
                raise BridgeUnavailable(f"coordinator not reachable at {self.host}:{self.port}") from e
            self._reader, self._writer = reader, writer
            self._reader_task = asyncio.create_task(self._read_loop(reader))

    async def _read_loop(self, reader: asyncio.StreamReader) -> None:
        try:
            while True:
                line = await reader.readline()
                if not line:
                    break
                try:
                    msg = json.loads(line)
                except ValueError:
                    continue
                fut = self._pending.pop(msg.get("id"), None)
                if fut is not None and not fut.done():
                    fut.set_result(msg)
        except (OSError, asyncio.LimitOverrunError, ValueError):
            pass
        finally:
            self._drop(reader)

    def _drop(self, reader: asyncio.StreamReader) -> None:
        if reader is self._reader:  # ignore a late end of an older connection
            if self._writer is not None:
                self._writer.close()
            self._reader = self._writer = None
            pending, self._pending = self._pending, {}
            for fut in pending.values():
                if not fut.done():
                    fut.set_exception(BridgeUnavailable("connection to the coordinator was lost"))

    async def call(self, op: str, timeout: float = 5.0, **args: Any) -> dict:
        """Sends one request and returns the reply body. Raises BridgeError / BridgeUnavailable / TimeoutError."""
        await self._ensure()
        assert self._writer is not None
        rid = self._next_id
        self._next_id += 1
        fut: asyncio.Future = asyncio.get_running_loop().create_future()
        self._pending[rid] = fut
        try:
            self._writer.write((json.dumps({"id": rid, "op": op, **args}) + "\n").encode())
            await self._writer.drain()
            reply = await asyncio.wait_for(fut, timeout)
        except (OSError, ConnectionError) as e:
            raise BridgeUnavailable("connection to the coordinator was lost") from e
        finally:
            self._pending.pop(rid, None)
        if not reply.get("ok"):
            raise BridgeError(reply.get("error", "request failed"), reply.get("code", "bad_request"))
        return reply

    async def close(self) -> None:
        if self._writer is not None:
            self._writer.close()
        if self._reader_task is not None:
            self._reader_task.cancel()
        self._reader = self._writer = None
