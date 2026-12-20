"""Settings, read from the environment each time so tests can change them."""
import os
import tempfile
from pathlib import Path


def bridge_address() -> tuple[str, int]:
    """Where the coordinator's bridge listens (SHARDVAULT_BRIDGE, default 127.0.0.1:7070)."""
    value = os.environ.get("SHARDVAULT_BRIDGE", "127.0.0.1:7070")
    host, _, port = value.rpartition(":")
    return host or "127.0.0.1", int(port)


def transfer_dir() -> Path:
    """Folder for uploads waiting for the coordinator and for downloads it has written.

    Files move by local path, not through the socket (D-028): the API and the coordinator
    must run on the same machine.
    """
    d = Path(os.environ.get("SHARDVAULT_TRANSFER_DIR", Path(tempfile.gettempdir()) / "shardvault_transfers"))
    d.mkdir(parents=True, exist_ok=True)
    return d


QUICK_TIMEOUT_S = 5.0     # snapshot, crash, cut ...
TRANSFER_TIMEOUT_S = 600  # put / get of a big file
