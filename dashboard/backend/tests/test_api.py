"""Every endpoint against the fake coordinator."""
import os


def test_health_reports_the_coordinator(api):
    r = api.get("/health").json()
    assert r["status"] == "ok" and r["coordinator"] is True


def test_health_without_coordinator_still_answers(api_no_coordinator):
    r = api_no_coordinator.get("/health")
    assert r.status_code == 200 and r.json()["coordinator"] is False


def test_snapshot_nodes_metrics(api):
    s = api.get("/snapshot").json()
    assert len(s["nodes"]) == 6 and "id" not in s and "ok" not in s
    n = api.get("/nodes").json()
    assert [x["zone"] for x in n["nodes"]] == list("AABBCC") and len(n["zones"]) == 3
    m = api.get("/metrics").json()
    assert m["health"]["histogram"]["full"] == 0 and m["precopy"] is True


def test_upload_list_download_delete_roundtrip(api, fake):
    data = os.urandom(3_000_000)
    r = api.post("/files", files={"file": ("report.bin", data)})
    assert r.status_code == 200 and r.json()["size"] == len(data) and r.json()["name"] == "report.bin"
    assert [f["name"] for f in api.get("/files").json()["files"]] == ["report.bin"]
    d = api.get("/files/report.bin")
    assert d.status_code == 200 and d.content == data
    assert "report.bin" in d.headers["content-disposition"]
    assert api.delete("/files/report.bin").json()["chunks_freed"] == 1
    assert api.get("/files").json()["files"] == []


def test_temp_files_are_removed(api, fake, tmp_path):
    api.post("/files", files={"file": ("a.bin", b"x" * 1000)})
    api.get("/files/a.bin")
    assert list((tmp_path / "transfers").iterdir()) == []


def test_unknown_file_is_404(api):
    assert api.get("/files/nope.bin").status_code == 404
    assert api.delete("/files/nope.bin").status_code == 404


def test_bad_file_names_are_rejected(api):
    assert api.post("/files", files={"file": ("", b"x")}).status_code in (400, 422)
    assert api.get("/files/a%3Ab").status_code == 422  # a:b


def test_crash_and_restore(api, fake):
    assert api.post("/nodes/3/crash").status_code == 200
    assert api.get("/nodes").json()["nodes"][2]["state"] == "dead"
    assert api.post("/nodes/3/restore").status_code == 200
    assert api.get("/nodes").json()["nodes"][2]["state"] == "alive"
    assert api.post("/nodes/0/crash").status_code == 422
    assert api.post("/nodes/7/crash").status_code == 422
    assert api.post("/nodes/x/crash").status_code == 422


def test_power_cuts(api, fake):
    r = api.post("/power-cuts", json={"zone": "B", "in_s": 15, "duration_s": 20})
    assert r.status_code == 200 and r.json()["cut_id"] == 1
    assert api.post("/power-cuts", json={"zone": "C", "at": "18:30", "duration_s": 60}).status_code == 200
    assert [c["zone"] for c in api.get("/power-cuts").json()["cuts"]] == ["B", "C"]
    assert api.delete("/power-cuts/1").status_code == 200
    assert api.delete("/power-cuts/1").status_code == 404


def test_power_cut_input_is_validated(api, fake):
    bad = [
        {"zone": "D", "in_s": 1, "duration_s": 5},            # no such zone
        {"zone": "A", "in_s": 1, "duration_s": 0},            # duration must be > 0
        {"zone": "A", "in_s": -1, "duration_s": 5},           # start in the past
        {"zone": "A", "duration_s": 5},                       # no start
        {"zone": "A", "in_s": 1, "at": "10:00", "duration_s": 5},  # two starts
        {"zone": "A", "at": "25:00", "duration_s": 5},        # not a time
        {"zone": "A", "in_s": "soon", "duration_s": 5},
    ]
    for body in bad:
        assert api.post("/power-cuts", json=body).status_code == 422, body
    assert not any(r["op"] == "cut_add" for r in fake.requests)  # nothing reached the coordinator


def test_zone_power(api):
    assert api.post("/zones/B/power", json={"on": False}).status_code == 200
    assert api.post("/zones/b/power", json={"on": True}).status_code == 422
    assert api.post("/zones/B/power", json={}).status_code == 422


def test_settings(api, fake):
    r = api.put("/settings", json={"precopy": False, "lead_s": 12})
    assert r.json() == {"precopy": False, "lead": 12}
    assert api.get("/snapshot").json()["precopy"] is False
    assert api.put("/settings", json={}).status_code == 422
    assert api.put("/settings", json={"lead_s": -1}).status_code == 422


def test_events(api):
    assert len(api.get("/events").json()["events"]) == 1
    assert api.get("/events?since=1").json()["events"] == []
    assert api.get("/events?since=-1").status_code == 422
