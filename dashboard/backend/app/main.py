"""ShardVault dashboard backend (FastAPI).

Translates REST calls into requests on the coordinator's TCP bridge (127.0.0.1:7070 by default),
see docs/protocol.md. Files are exchanged with the coordinator by local path (D-028).
"""
import os
import re
import uuid
from contextlib import asynccontextmanager
from typing import Annotated

from fastapi import FastAPI, File, HTTPException, Path, Query, Request, UploadFile
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse
from starlette.background import BackgroundTask

from . import config
from .bridge import BridgeClient, BridgeError, BridgeUnavailable
from .models import PowerCutIn, SettingsIn, Zone, ZonePowerIn


@asynccontextmanager
async def lifespan(app: FastAPI):
    host, port = config.bridge_address()
    app.state.bridge = BridgeClient(host, port)
    yield
    await app.state.bridge.close()


app = FastAPI(title="ShardVault API", version="0.4.0", lifespan=lifespan)

app.add_middleware(
    CORSMiddleware,
    allow_origins=["http://localhost:5173", "http://127.0.0.1:5173"],  # Vite dev server
    allow_methods=["*"],
    allow_headers=["*"],
)


async def call(request: Request, op: str, timeout: float = config.QUICK_TIMEOUT_S, **args):
    """One bridge request, with coordinator errors mapped to HTTP errors."""
    client: BridgeClient | None = getattr(request.app.state, "bridge", None)
    if client is None:
        raise HTTPException(503, "the API has not started its coordinator client")
    try:
        return await client.call(op, timeout=timeout, **args)
    except BridgeUnavailable as e:
        raise HTTPException(503, str(e))
    except TimeoutError:
        raise HTTPException(504, "the coordinator did not answer in time")
    except BridgeError as e:
        raise HTTPException(404 if e.code == "not_found" else 400, e.message)


def _strip(reply: dict) -> dict:
    return {k: v for k, v in reply.items() if k not in ("id", "ok")}


# ---------------------------------------------------------------- status

@app.get("/health")
async def health(request: Request) -> dict:
    client: BridgeClient | None = getattr(request.app.state, "bridge", None)
    coordinator = False
    if client is not None:
        try:
            await client.call("snapshot", timeout=2.0)
            coordinator = True
        except (BridgeUnavailable, BridgeError, TimeoutError):
            pass
    return {"status": "ok", "service": "shardvault-api", "coordinator": coordinator}


@app.get("/snapshot")
async def snapshot(request: Request) -> dict:
    return _strip(await call(request, "snapshot"))


@app.get("/nodes")
async def nodes(request: Request) -> dict:
    s = await call(request, "snapshot")
    return {"nodes": s["nodes"], "zones": s["zones"]}


@app.get("/metrics")
async def metrics(request: Request) -> dict:
    s = await call(request, "snapshot")
    return {"time": s["time"], "precopy": s["precopy"], "lead": s["lead"], "counts": s["counts"], "health": s["health"]}


@app.get("/events")
async def events(request: Request, since: Annotated[int, Query(ge=0)] = 0) -> dict:
    return _strip(await call(request, "events", since=since))


# ---------------------------------------------------------------- files

_BAD_NAME = re.compile(r'[\\/:*?"<>|\x00-\x1f]')


def _clean_name(name: str | None) -> str:
    name = (name or "").strip()
    if not name or name in (".", "..") or _BAD_NAME.search(name):
        raise HTTPException(422, "file name is empty or contains characters that are not allowed")
    return name


@app.get("/files")
async def list_files(request: Request) -> dict:
    return _strip(await call(request, "files"))


@app.post("/files")
async def upload(request: Request, file: Annotated[UploadFile, File()]) -> dict:
    name = _clean_name(os.path.basename(file.filename or ""))
    tmp = config.transfer_dir() / f"up_{uuid.uuid4().hex}"
    try:
        with open(tmp, "wb") as out:  # streamed to disk, 1 MB at a time
            while chunk := await file.read(1024 * 1024):
                out.write(chunk)
        reply = await call(request, "put", timeout=config.TRANSFER_TIMEOUT_S, path=str(tmp), name=name)
    finally:
        tmp.unlink(missing_ok=True)
    return _strip(reply)


@app.get("/files/{name}")
async def download(request: Request, name: str):
    name = _clean_name(name)
    tmp = config.transfer_dir() / f"down_{uuid.uuid4().hex}"
    try:
        await call(request, "get", timeout=config.TRANSFER_TIMEOUT_S, name=name, out=str(tmp))
    except BaseException:
        tmp.unlink(missing_ok=True)
        raise
    return FileResponse(tmp, filename=name, media_type="application/octet-stream",
                        background=BackgroundTask(lambda: tmp.unlink(missing_ok=True)))


@app.delete("/files/{name}")
async def delete_file(request: Request, name: str) -> dict:
    return _strip(await call(request, "delete", timeout=60.0, name=_clean_name(name)))


# ---------------------------------------------------------------- failures and power

Rank = Annotated[int, Path(ge=1, le=6)]


@app.post("/nodes/{rank}/crash")
async def crash(request: Request, rank: Rank) -> dict:
    return _strip(await call(request, "crash", rank=rank))


@app.post("/nodes/{rank}/restore")
async def restore(request: Request, rank: Rank) -> dict:
    return _strip(await call(request, "restore", rank=rank))


@app.get("/power-cuts")
async def list_cuts(request: Request) -> dict:
    s = await call(request, "snapshot")
    return {"cuts": s["cuts"], "precopy": s["precopy"], "lead": s["lead"]}


@app.post("/power-cuts")
async def add_cut(request: Request, body: PowerCutIn) -> dict:
    args = {"zone": body.zone, "duration_s": body.duration_s}
    if body.in_s is not None:
        args["in_s"] = body.in_s
    else:
        args["at"] = body.at
    return _strip(await call(request, "cut_add", **args))


@app.delete("/power-cuts/{cut_id}")
async def remove_cut(request: Request, cut_id: int) -> dict:
    return _strip(await call(request, "cut_remove", cut_id=cut_id))


@app.post("/zones/{zone}/power")
async def zone_power(request: Request, zone: Zone, body: ZonePowerIn) -> dict:
    return _strip(await call(request, "power", zone=zone, on=body.on))


@app.put("/settings")
async def settings(request: Request, body: SettingsIn) -> dict:
    if body.precopy is None and body.lead_s is None:
        raise HTTPException(422, "give precopy and/or lead_s")
    out: dict = {}
    if body.precopy is not None:
        out.update(_strip(await call(request, "precopy", on=body.precopy)))
    if body.lead_s is not None:
        out.update(_strip(await call(request, "lead", seconds=body.lead_s)))
    return out
