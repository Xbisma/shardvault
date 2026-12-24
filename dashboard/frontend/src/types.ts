// Mirrors the coordinator's snapshot (docs/protocol.md section 2) as FastAPI forwards it.
export type NodeState = 'alive' | 'leaving' | 'off' | 'dead'

export interface NodeInfo {
  rank: number
  zone: string
  state: NodeState
  heartbeat_age: number
  chunks: number
  mb: number
  crashed: boolean
  power_off: boolean
}

export interface ZoneInfo {
  zone: string
  powered: boolean
  lead_window: boolean
  cut: { id: number; starts_in: number; ends_in: number } | null
}

export type CutStatus = 'scheduled' | 'lead' | 'off' | 'done'

export interface CutInfo {
  id: number
  zone: string
  start: number
  duration: number
  status: CutStatus
  lead_starts_in: number
  starts_in: number
  ends_in: number
}

export interface Health {
  nodes_up: number
  nodes_staying: number
  desired_copies: number
  histogram: { full: number; two: number; one: number; zero: number }
  repairs: { in_flight: number; done: number; failed: number }
  below_target: number
  protection: { state: 'off' | 'idle' | 'last_cut' | 'copying' | 'protected'; seconds: number | null; unprotected: number }
  precopied: { copies: number; mb: number }
  last_cut_unprotected: number
  trimmed: number
  chunk_seconds: { below_full: number; at_risk: number; unavailable: number }
  last_recovery: number | null
}

export interface Snapshot {
  time: number
  wall: number
  precopy: boolean
  lead: number
  nodes: NodeInfo[]
  zones: ZoneInfo[]
  cuts: CutInfo[]
  health: Health
  counts: { files: number; chunks: number }
  last_event_id: number
}

export interface EventRec {
  id: number
  time: number
  event: string
  node: number
  detail: string
}

export interface FileInfo {
  name: string
  size: number
  chunks: number
  version: number
  chunk_ids: string[] // 8 characters each, in file order
}

export interface ChunkInfo {
  id: string
  size: number
  nodes: number[] // ranks that hold a copy, including nodes that are down right now
}
