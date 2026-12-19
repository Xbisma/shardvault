"""ShardVault dashboard backend (FastAPI).

Phase 0: only a health endpoint. In Phase 4 this talks to the MPI
coordinator over the TCP JSON bridge (127.0.0.1:7070), see docs/protocol.md.
"""
from fastapi import FastAPI
from fastapi.middleware.cors import CORSMiddleware

app = FastAPI(title="ShardVault API", version="0.1.0")

app.add_middleware(
    CORSMiddleware,
    allow_origins=["http://localhost:5173"],  # Vite dev server
    allow_methods=["*"],
    allow_headers=["*"],
)


@app.get("/health")
def health() -> dict:
    return {"status": "ok", "service": "shardvault-api"}
