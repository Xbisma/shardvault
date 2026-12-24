"""End-to-end test against the REAL coordinator with 7 MPI ranks (run by scripts\\bridgetest.ps1).

Skipped unless SHARDVAULT_E2E=1. The script starts the cluster with --bridge on a temporary data
folder and sets SHARDVAULT_BRIDGE and SHARDVAULT_E2E_DATA. The tests depend on each other and run in order.
"""
import asyncio
import os
import time
from pathlib import Path

import pytest
from fastapi.testclient import TestClient

from app.bridge import BridgeClient

pytestmark = [
    pytest.mark.e2e,
    pytest.mark.skipif(os.environ.get("SHARDVAULT_E2E") != "1", reason="needs scripts\\bridgetest.ps1"),
]

DATA = Path(os.environ.get("SHARDVAULT_E2E_DATA", "."))


@pytest.fixture(scope="module")
def api():
    from app.main import app

    with TestClient(app) as c:
        yield c


def states(api):
    return [n["state"] for n in api.get("/nodes").json()["nodes"]]


def wait_for(cond, timeout, step=0.25):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        v = cond()
        if v:
            return v
        time.sleep(step)
    return None


def chunk_files():
    return list(DATA.glob("node_*/*.chunk"))


def test_1_snapshot_shows_six_alive_nodes(api):
    assert api.get("/health").json()["coordinator"] is True
    s = api.get("/snapshot").json()
    assert [n["state"] for n in s["nodes"]] == ["alive"] * 6
    assert [n["zone"] for n in s["nodes"]] == list("AABBCC")
    assert s["precopy"] is True


def test_2_upload_list_download_identical(api, tmp_path):
    data = os.urandom(8 * 1024 * 1024 + 777)
    r = api.post("/files", files={"file": ("report.bin", data)})
    assert r.status_code == 200, r.text
    assert r.json()["chunks"] == 9
    assert [f["name"] for f in api.get("/files").json()["files"]] == ["report.bin"]
    d = api.get("/files/report.bin")
    assert d.status_code == 200 and d.content == data
    assert api.get("/files/missing.bin").status_code == 404


def test_2b_files_say_where_every_chunk_is(api):
    r = api.get("/files").json()
    ids = r["files"][0]["chunk_ids"]
    assert len(ids) == 9 and all(len(i) == 8 for i in ids)
    chunks = {c["id"]: c for c in r["chunk_map"]}
    assert set(chunks) == set(ids)
    assert sum(chunks[i]["size"] for i in ids) == 8 * 1024 * 1024 + 777
    for c in chunks.values():
        assert sorted((n - 1) // 2 for n in c["nodes"]) == [0, 1, 2], "one copy in every zone"
        for n in c["nodes"]:
            assert list(DATA.glob(f"node_{n}/{c['id']}*.chunk")), f"node {n} does not hold {c['id']}"
    ev = {e["event"]: e["detail"] for e in api.get("/events").json()["events"]}
    assert ev["file_stored"] == "name=report.bin chunks=9"
    assert ev["file_downloaded"] == "name=report.bin"


def test_3_crash_is_detected_and_restore_revives(api):
    assert api.post("/nodes/3/crash").status_code == 200
    assert wait_for(lambda: states(api)[2] == "dead", 6), "node 3 not declared dead within 6 s"
    assert api.post("/nodes/3/restore").status_code == 200
    assert wait_for(lambda: states(api)[2] == "alive", 5), "node 3 not alive again"
    assert api.post("/nodes/9/crash").status_code == 422


def test_4_scheduled_cut_leaving_off_alive_with_protected_event(api):
    # make sure the previous test left a quiet cluster
    assert wait_for(lambda: all(s == "alive" for s in states(api)), 5)
    assert api.put("/settings", json={"precopy": True, "lead_s": 4}).status_code == 200
    since = api.get("/snapshot").json()["last_event_id"]
    assert api.post("/power-cuts", json={"zone": "B", "in_s": 8, "duration_s": 6}).status_code == 200

    seen = []
    end = time.monotonic() + 30
    while time.monotonic() < end:
        st = states(api)[2]  # node 3 is in zone B
        if not seen or seen[-1] != st:
            seen.append(st)
        if seen[-3:] == ["leaving", "off", "alive"]:
            break
        time.sleep(0.2)
    assert seen[-3:] == ["leaving", "off", "alive"], f"node 3 went through {seen}"

    ev = api.get(f"/events?since={since}").json()["events"]
    names = [e["event"] for e in ev]
    assert "protected" in names, names
    assert "power_off" in names and "power_on" in names
    assert [e["detail"] for e in ev if e["event"] == "power_off"] == ["zone=B unprotected=0"] * 2
    assert api.get("/snapshot").json()["health"]["last_cut_unprotected"] == 0
    assert not any(e["event"] == "node_dead" and e["node"] == 3 for e in ev), "a planned cut must not be a node_dead"


def test_5_snapshot_stays_fast_during_a_big_upload(tmp_path):
    big = tmp_path / "big.bin"
    with open(big, "wb") as f:
        for _ in range(96):
            f.write(os.urandom(1024 * 1024))
    host, port = os.environ["SHARDVAULT_BRIDGE"].rsplit(":", 1)

    async def go():
        c = BridgeClient(host, int(port))
        await c.call("snapshot")
        put = asyncio.create_task(c.call("put", timeout=120, path=str(big), name="big.bin"))
        latencies = []
        while not put.done():
            t = time.monotonic()
            await c.call("snapshot", timeout=5)
            latencies.append(time.monotonic() - t)
            await asyncio.sleep(0.05)
        reply = await put
        await c.close()
        return latencies, reply

    latencies, reply = asyncio.run(go())
    assert reply["ok"] and reply["chunks"] == 96
    assert len(latencies) >= 3, f"only {len(latencies)} snapshot(s) answered during the upload"
    assert max(latencies) < 1.0, f"a snapshot took {max(latencies):.2f} s during the upload"


def test_6_delete_frees_chunks_on_disk(api):
    assert len(chunk_files()) > 0
    assert api.delete("/files/big.bin").status_code == 200
    assert api.delete("/files/report.bin").status_code == 200
    assert api.get("/files").json()["files"] == []
    assert wait_for(lambda: not chunk_files(), 5), f"{len(chunk_files())} chunk file(s) left on disk"
    assert api.delete("/files/report.bin").status_code == 404


def test_7_shutdown_stops_the_coordinator():
    host, port = os.environ["SHARDVAULT_BRIDGE"].rsplit(":", 1)

    async def go():
        c = BridgeClient(host, int(port))
        r = await c.call("shutdown")
        await c.close()
        return r

    assert asyncio.run(go())["ok"] is True
