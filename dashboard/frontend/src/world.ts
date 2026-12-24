// What the dashboard shows, worked out from the coordinator's data. Pure functions, no React.
import type { ChunkInfo, EventRec, FileInfo, Snapshot } from './types'

export const ZONES = ['A', 'B', 'C']
export const MB = 1048576
export const WANT = 3 // copies of every chunk
const FOREVER = 3e7 // a longer cut means "until power is switched on again"

// Windows per building: rows of three (the look of each node's house).
export const ROWS = [3, 4, 4, 3, 3, 4]

export interface Windows {
  slots: (string | null)[]
  extra: string[] // chunks that did not fit
}

export interface Data {
  snap: Snapshot
  at: number // performance.now() when the snapshot arrived
  files: FileInfo[]
  chunks: Map<string, ChunkInfo>
  windows: Windows[]
}

export interface Cut {
  id: number
  z: number
  startsIn: number
  endsIn: number
  duration: number
  manual: boolean
  state: 'planned' | 'on' | 'done'
}

export interface Node {
  rank: number
  z: number
  up: boolean
  crashed: boolean
  age: number // of the last heartbeat, when the snapshot was taken
  silent: number
  chunks: number
  mb: number
}

export interface World {
  time: number
  pre: boolean
  lead: number
  cuts: Cut[]
  power: boolean[]
  soon: boolean[] // zones with a cut inside the lead time
  nodes: Node[]
  files: FileInfo[]
  chunks: Map<string, ChunkInfo>
}

export const secs = (x: number) => `${Math.max(0, Math.ceil(x - 0.0001))} s`
export const plural = (n: number, w: string) => `${n} ${w}${n === 1 ? '' : 's'}`
export const size = (b: number) =>
  b >= MB ? `${(b / MB).toFixed(b / MB < 10 ? 2 : 1).replace(/(\.\d)0$/, '$1')} MB` : `${Math.ceil(b / 1024)} KB`

// Snapshots arrive once per second; `elapsed` seconds later the countdowns have moved on.
export function worldAt(d: Data, elapsed: number): World {
  const { snap } = d
  const cuts = snap.cuts.map((c): Cut => {
    const startsIn = c.starts_in - elapsed
    const endsIn = c.ends_in - elapsed
    return {
      id: c.id, z: ZONES.indexOf(c.zone), startsIn, endsIn, duration: c.duration, manual: c.duration > FOREVER,
      state: startsIn > 0 ? 'planned' : endsIn > 0 ? 'on' : 'done',
    }
  })
  const power = ZONES.map((_, z) => !cuts.some((c) => c.z === z && c.state === 'on'))
  const soon = ZONES.map((_, z) => cuts.some((c) => c.z === z && c.state === 'planned' && c.startsIn <= snap.lead))
  const nodes = snap.nodes.map((n): Node => {
    const z = ZONES.indexOf(n.zone)
    const answers = n.state === 'alive' || n.state === 'leaving'
    return {
      rank: n.rank, z, crashed: n.crashed, up: answers && !n.crashed && power[z],
      age: n.heartbeat_age, silent: n.heartbeat_age + elapsed, chunks: n.chunks, mb: n.mb,
    }
  })
  return { time: snap.time + elapsed, pre: snap.precopy, lead: snap.lead, cuts, power, soon, nodes, files: d.files, chunks: d.chunks }
}

export const stays = (w: World) => (n: Node) => n.up && !w.soon[n.z]

// How many chunks have 3 or more, 2, 1 and 0 copies on the nodes that pass the test.
export function counts(w: World, test: (n: Node) => boolean): number[] {
  const ok = new Set(w.nodes.filter(test).map((n) => n.rank))
  const out = [0, 0, 0, 0]
  for (const c of w.chunks.values()) out[3 - Math.min(3, c.nodes.filter((r) => ok.has(r)).length)]++
  return out
}

export function openable(w: World, f: FileInfo): boolean {
  const up = new Set(w.nodes.filter((n) => n.up).map((n) => n.rank))
  return f.chunk_ids.every((id) => w.chunks.get(id)?.nodes.some((r) => up.has(r)))
}

// Every chunk keeps its window while it stays on the node; a new one takes a free window.
export function placeChunks(prev: Windows | undefined, rows: number, held: string[]): Windows {
  const keep = new Set(held)
  const slots = prev ? prev.slots.map((c) => (c && keep.has(c) ? c : null)) : Array<string | null>(rows * 3).fill(null)
  const shown = new Set(slots)
  const extra: string[] = []
  for (const c of held) {
    if (shown.has(c)) continue
    const free = slots.flatMap((x, i) => (x ? [] : [i]))
    if (free.length) slots[free[parseInt(c, 16) % free.length]] = c
    else extra.push(c)
  }
  return { slots, extra }
}

// The two big lines at the top. `copying`: copies are being made, or still shown on their way.
export function headline(w: World, copying: boolean): [string, string] {
  const live = counts(w, (n) => n.up)
  const missing = copying || live[1] + live[2] > 0
  const off = w.power.flatMap((p, z) => (p ? [] : [z]))
  const next = w.cuts.filter((c) => c.state === 'planned').sort((a, b) => a.startsIn - b.startsIn)[0]
  const canRebuild = w.nodes.filter((n) => n.up).length >= WANT
  if (live[3]) {
    const n = w.files.filter((f) => !openable(w, f)).length
    return [`${plural(n, 'file')} can’t be opened.`, `Bring a node or a zone back to reach ${n === 1 ? 'it' : 'them'}.`]
  }
  if (off.length) {
    const c = w.cuts.find((k) => k.z === off[0] && k.state === 'on')
    const first = off.length > 1
      ? `Zones ${off.map((z) => ZONES[z]).join(' and ')} are dark.`
      : `Zone ${ZONES[off[0]]} is dark${c && !c.manual ? ` for ${secs(c.endsIn)} more.` : '.'}`
    const second = !copying ? '' : w.pre && w.soon.some(Boolean) ? ' Copying ahead of the next cut.' : ' Rebuilding lost copies.'
    return [first, `Every file still opens.${second}`]
  }
  if (next && next.startsIn < 100) {
    const first = `Zone ${ZONES[next.z]} goes dark in ${secs(next.startsIn)}.`
    if (!w.pre) return [first, 'Nothing is being copied ahead of it.']
    if (next.startsIn > w.lead) return [first, `Copying starts in ${secs(next.startsIn - w.lead)}.`]
    const staying = w.nodes.filter(stays(w)).length
    if (!staying) return [first, 'No zone will be left to copy to.']
    // With fewer than three nodes left, one copy on each of them is the best there is.
    const short = counts(w, stays(w)).slice(4 - Math.min(WANT, staying)).some((n) => n > 0)
    return [first, copying || short ? 'Moving its copies to safety now.' : 'Its files are already safe elsewhere.']
  }
  const bad = w.nodes.filter((n) => n.crashed)
  if (bad.length) {
    const rebuild = canRebuild ? `Rebuilding ${bad.length === 1 ? 'its' : 'their'} copies on the others.` : 'Too few nodes are left for three copies.'
    return [
      bad.length === 1 ? `Node ${bad[0].rank} has crashed.` : `${bad.length} nodes have crashed.`,
      missing ? rebuild : 'Every chunk is back to three copies.',
    ]
  }
  return ['All three zones have power.', !w.files.length ? 'Upload a file to begin.' : missing ? 'Rebuilding lost copies.' : 'Every chunk has three copies.']
}

export interface LogLine {
  id: number
  time: number
  text: string
  tone: 0 | 1 | 2 // normal, important, bad
}

// The coordinator's events in plain words, newest first. Events that only matter for debugging are left out.
export function logLines(newestFirst: EventRec[], zoneOf: (rank: number) => number): LogLine[] {
  const out: LogLine[] = []
  const cutZone = new Map<string, string>()
  const dark = new Set<string>()
  const leaving = new Set<string>()
  let lastLeaving = ''
  let saidProtected = ''
  const list = newestFirst.slice().reverse()
  for (const e of list) {
    const say = (text: string, tone: LogLine['tone'] = 0) => out.push({ id: e.id, time: e.time, text, tone })
    const get = (key: string) => new RegExp(`(?:^| )${key}=(\\S+)`).exec(e.detail)?.[1] ?? ''
    const chunk = e.detail.slice(0, 4)
    const file = /^name=(.*?)(?: chunks(?:_freed)?=\d+)?$/.exec(e.detail)?.[1] ?? ''
    switch (e.event) {
      case 'coordinator_start': say(`Storage started with ${get('nodes')} nodes`); break
      case 'crash_cmd': say(`Node ${e.node} crashed`, 2); break
      case 'restore_cmd': say(`Node ${e.node} restarted`, 1); break
      case 'node_dead': say(`Node ${e.node} has been silent for 3 s and counts as lost`); break
      case 'node_leaving': leaving.add(lastLeaving = ZONES[zoneOf(e.node)]); break
      case 'protected':
        if (saidProtected !== lastLeaving) say(`Finished copying ahead of the zone ${lastLeaving} cut`)
        saidProtected = lastLeaving
        break
      case 'recovered': say('Finished rebuilding lost copies', 1); break
      case 'repair_done':
        saidProtected = ''
        say(`Copied ${chunk} from node ${get('from')} to node ${e.node}`)
        break
      case 'repair_failed': say(`Could not copy ${chunk} to node ${e.node}`, 2); break
      case 'repair_cancelled': say(`Stopped copying ${chunk}: node ${e.node} went down`); break
      case 'bad_copy': say(`Node ${e.node} had a damaged copy of ${chunk}. Making a new one`, 2); break
      case 'trim_done': { const n = Number(get('copies')); say(`Cleared ${n} extra ${n === 1 ? 'copy' : 'copies'}`); break }
      case 'strays_deleted': say(`Removed old copies from node ${e.node}`); break
      case 'upload_discarded': say('An upload failed and was cleaned up', 2); break
      case 'metadata_not_saved': say('The file list could not be saved. Trying again', 2); break
      case 'file_stored': say(`Stored ${file} as ${plural(Number(/\d+$/.exec(e.detail)?.[0]), 'chunk')}`); break
      case 'file_downloaded': say(`Downloaded ${file}`); break
      case 'file_deleted': say(`Deleted ${file}`); break
      case 'precopy_on': say('Copy ahead of cuts turned on'); break
      case 'precopy_off': say('Copy ahead of cuts turned off'); break
      case 'cut_scheduled':
        cutZone.set(get('id'), get('zone'))
        if (Number(get('duration')) < FOREVER) say(`Planned a ${Math.round(Number(get('duration')))} s cut for zone ${get('zone')}`)
        break
      case 'cut_removed': say(cutZone.has(get('id')) ? `Removed the zone ${cutZone.get(get('id'))} cut` : 'Removed a cut'); break
      case 'power_off': {
        const zone = get('zone')
        if (dark.has(zone)) break // one event per node, one line per zone
        const lost = get('unprotected')
        leaving.delete(zone)
        const alone = !dark.size && !leaving.size && !list.some((o) => o.event === 'power_off' && Math.abs(o.time - e.time) < 0.5 && !o.detail.startsWith(`zone=${zone}`))
        const safe = alone ? 'Every chunk kept three copies elsewhere' : 'Every chunk is still safe elsewhere'
        dark.add(zone)
        if (lost === '') say(`Zone ${zone} went dark`, 1)
        else if (lost === '0') say(`Zone ${zone} went dark. ${safe}`, 1)
        else say(`Zone ${zone} went dark. ${plural(Number(lost), 'chunk')} dropped below three copies`, 2)
        break
      }
      case 'power_on': {
        const zone = get('zone')
        const last = out.findLast((l) => l.text === `Zone ${zone} has power again`)
        dark.delete(zone)
        if (saidProtected === zone) saidProtected = ''
        if (!last || e.time - last.time > 0.5) say(`Zone ${zone} has power again`, 1)
        break
      }
    }
  }
  return out.reverse()
}

export interface Sample {
  t: number
  counts: number[]
  dark: boolean[]
}

// Paths for the two-minute chart: x is seconds (120 = now), copies in 0..160, one dark bar per zone below.
export function drawHistory(history: Sample[]) {
  const areas = ['', '', '', '']
  let dark = ''
  if (!history.length) return { areas, dark, max: 1 }
  const now = history[history.length - 1].t
  const max = Math.max(1, ...history.map((h) => h.counts.reduce((a, b) => a + b, 0)))
  history.forEach((h, i) => {
    const x = Math.max(0, 120 - (now - h.t))
    const nx = i + 1 < history.length ? 120 - (now - history[i + 1].t) : 120
    if (nx <= 0) return
    const w = (nx - x + 0.05).toFixed(2)
    let y = 160
    h.counts.forEach((n, k) => {
      if (!n) return
      const high = (n / max) * 160
      y -= high
      areas[k] += `M${x.toFixed(2)} ${y.toFixed(2)}h${w}v${high.toFixed(2)}h-${w}z`
    })
    h.dark.forEach((off, z) => {
      if (off) dark += `M${x.toFixed(2)} ${171 + z * 19}h${w}v12h-${w}z`
    })
  })
  return { areas, dark, max }
}
