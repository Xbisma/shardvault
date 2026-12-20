"""The bridge client: out-of-order replies, errors, loss of the coordinator and recovery."""
import asyncio
import time

import pytest

from app.bridge import BridgeClient, BridgeError, BridgeUnavailable
from tests.fake_coordinator import FakeCoordinator


def run(coro):
    return asyncio.run(coro)


def test_replies_may_arrive_out_of_order(fake, tmp_path):
    src = tmp_path / "f.bin"
    src.write_bytes(b"x" * 100)
    fake.put_delay = 0.8

    async def go():
        c = BridgeClient("127.0.0.1", fake.port)
        t0 = time.monotonic()
        slow = asyncio.create_task(c.call("put", timeout=10, path=str(src), name="f"))
        await asyncio.sleep(0.1)
        snap = await c.call("snapshot")           # asked after the put, answered before it
        t_snap = time.monotonic() - t0
        put = await slow
        t_put = time.monotonic() - t0
        await c.close()
        return snap, put, t_snap, t_put

    snap, put, t_snap, t_put = run(go())
    assert len(snap["nodes"]) == 6 and put["ok"]
    assert t_snap < 0.5 < t_put                    # the quick request did not wait for the slow one


def test_error_replies_become_exceptions(fake):
    async def go():
        c = BridgeClient("127.0.0.1", fake.port)
        with pytest.raises(BridgeError) as e:
            await c.call("get", name="nope", out="x")
        assert e.value.code == "not_found"
        with pytest.raises(BridgeError) as e2:
            await c.call("nonsense")
        assert e2.value.code == "bad_request"
        await c.close()

    run(go())


def test_unavailable_then_recovers_after_restart(fake):
    port = fake.port

    async def go():
        c = BridgeClient("127.0.0.1", port)
        await c.call("snapshot")
        fake.stop()                                # the coordinator goes away
        with pytest.raises(BridgeUnavailable):
            await c.call("snapshot")
        again = FakeCoordinator(port).start()      # ... and comes back on the same port
        try:
            for _ in range(40):
                try:
                    r = await c.call("snapshot")
                    break
                except BridgeUnavailable:
                    await asyncio.sleep(0.1)
            else:
                pytest.fail("the client never reconnected")
            assert len(r["nodes"]) == 6
        finally:
            await c.close()
            again.stop()

    run(go())


def test_pending_requests_fail_when_the_connection_drops(fake, tmp_path):
    src = tmp_path / "f.bin"
    src.write_bytes(b"x")
    fake.put_delay = 5

    async def go():
        c = BridgeClient("127.0.0.1", fake.port)
        slow = asyncio.create_task(c.call("put", timeout=20, path=str(src), name="f"))
        await asyncio.sleep(0.2)
        fake.stop()
        with pytest.raises(BridgeUnavailable):
            await asyncio.wait_for(slow, 5)
        await c.close()

    run(go())


def test_api_returns_503_without_a_coordinator(api_no_coordinator):
    for call in (lambda c: c.get("/snapshot"), lambda c: c.get("/files"), lambda c: c.post("/nodes/1/crash")):
        assert call(api_no_coordinator).status_code == 503


def test_api_recovers_when_the_coordinator_returns(fake, api):
    assert api.get("/snapshot").status_code == 200
    port = fake.port
    fake.stop()
    assert api.get("/snapshot").status_code == 503
    again = FakeCoordinator(port).start()
    try:
        deadline = time.monotonic() + 3
        status = 503
        while status != 200 and time.monotonic() < deadline:
            status = api.get("/snapshot").status_code
            time.sleep(0.1)
        assert status == 200
    finally:
        again.stop()
