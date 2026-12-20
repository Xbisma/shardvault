import pytest
from fastapi.testclient import TestClient

from .fake_coordinator import FakeCoordinator


@pytest.fixture
def fake(monkeypatch, tmp_path):
    f = FakeCoordinator().start()
    monkeypatch.setenv("SHARDVAULT_BRIDGE", f"127.0.0.1:{f.port}")
    monkeypatch.setenv("SHARDVAULT_TRANSFER_DIR", str(tmp_path / "transfers"))
    yield f
    try:
        f.stop()
    except Exception:
        pass  # a test may have stopped it already


@pytest.fixture
def api(fake):
    from app.main import app

    with TestClient(app) as client:  # the `with` runs the lifespan (creates the bridge client)
        yield client


@pytest.fixture
def api_no_coordinator(monkeypatch, tmp_path):
    """The API started while no coordinator is running."""
    monkeypatch.setenv("SHARDVAULT_BRIDGE", "127.0.0.1:1")  # nothing listens there
    monkeypatch.setenv("SHARDVAULT_TRANSFER_DIR", str(tmp_path / "transfers"))
    from app.main import app

    with TestClient(app) as client:
        yield client
