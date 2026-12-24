// npm test (node --test): the dashboard's wording and counting, without a browser.
import assert from 'node:assert/strict'
import { test } from 'node:test'
import type { EventRec, Snapshot } from '../src/types.ts'
import { counts, headline, logLines, placeChunks, size, stays, worldAt } from '../src/world.ts'
import type { Data } from '../src/world.ts'

const cut = (id: number, zone: string, starts_in: number, duration: number) =>
  ({ id, zone, start: 0, duration, status: 'scheduled' as const, lead_starts_in: 0, starts_in, ends_in: starts_in + duration })

function data(cuts: Snapshot['cuts'] = [], crashed: number[] = []): Data {
  const nodes = [1, 2, 3, 4, 5, 6].map((rank) => ({
    rank, zone: 'ABC'[Math.floor((rank - 1) / 2)], state: 'alive' as const, heartbeat_age: 0.2, chunks: 1, mb: 1,
    crashed: crashed.includes(rank), power_off: false,
  }))
  const chunk = { id: '7dde9a97', size: 1048576, nodes: [1, 3, 5] }
  return {
    snap: { time: 100, precopy: true, lead: 30, nodes, cuts } as unknown as Snapshot,
    at: 0, windows: [], chunks: new Map([[chunk.id, chunk]]),
    files: [{ name: 'a.bin', size: 1048576, chunks: 1, version: 1, chunk_ids: [chunk.id] }],
  }
}

test('a cut goes from planned to dark to finished between two snapshots', () => {
  const d = data([cut(1, 'B', 2, 5)])
  assert.deepEqual([0, 3, 8].map((s) => worldAt(d, s).cuts[0].state), ['planned', 'on', 'done'])
  assert.deepEqual([0, 3, 8].map((s) => worldAt(d, s).power[1]), [true, false, true])
})

test('copies in a zone that is about to lose power do not count as staying', () => {
  const w = worldAt(data([cut(1, 'B', 20, 5)]), 0)
  assert.deepEqual(counts(w, (n) => n.up), [1, 0, 0, 0])
  assert.deepEqual(counts(w, stays(w)), [0, 1, 0, 0])
})

test('the headline tells the most urgent thing', () => {
  const say = (d: Data, s = 0) => headline(worldAt(d, s), false).join(' ')
  assert.equal(say(data()), 'All three zones have power. Every chunk has three copies.')
  assert.equal(say(data([cut(1, 'B', 45, 20)])), 'Zone B goes dark in 45 s. Copying starts in 15 s.')
  assert.equal(say(data([cut(1, 'B', 45, 20)]), 50), 'Zone B is dark for 15 s more. Every file still opens.')
  assert.equal(say(data([], [1])), 'Node 1 has crashed. Rebuilding its copies on the others.')
  assert.equal(headline(worldAt(data([], [2]), 0), false)[1], 'Every chunk is back to three copies.')
  assert.equal(headline(worldAt(data([], [2]), 0), true)[1], 'Rebuilding its copies on the others.', 'parcels still in the air')
  assert.equal(say(data([], [1, 3, 5])), '1 file can’t be opened. Bring a node or a zone back to reach it.')
})

test('with two zones leaving, two copies on the third zone are all that is possible', () => {
  const d = data([cut(1, 'B', 6, 6), cut(2, 'C', 6, 6)])
  assert.equal(headline(worldAt(d, 0), false)[1], 'Moving its copies to safety now.')
  d.chunks.get('7dde9a97')!.nodes = [1, 2, 3]
  assert.equal(headline(worldAt(d, 0), false)[1], 'Its files are already safe elsewhere.')
  const all = data([cut(1, 'A', 6, 6), cut(2, 'B', 6, 6), cut(3, 'C', 6, 6)])
  assert.equal(headline(worldAt(all, 0), false)[1], 'No zone will be left to copy to.')
})

test('the log promises three copies only when one zone goes dark', () => {
  let id = 0
  const ev = (time: number, event: string, node: number, detail: string): EventRec => ({ id: ++id, time, event, node, detail })
  const text = (list: EventRec[]) => logLines(list.reverse(), (rank) => Math.floor((rank - 1) / 2)).map((l) => l.text).reverse()
  assert.deepEqual(text([ev(5, 'power_off', 3, 'zone=B unprotected=0'), ev(5, 'power_off', 5, 'zone=C unprotected=0')]),
    ['Zone B went dark. Every chunk is still safe elsewhere', 'Zone C went dark. Every chunk is still safe elsewhere'])
  assert.deepEqual(text([ev(1, 'node_leaving', 5, 'lead=30.0'), ev(5, 'power_off', 3, 'zone=B unprotected=0')]), ['Zone B went dark. Every chunk is still safe elsewhere'])
  assert.deepEqual(text([ev(1, 'node_leaving', 5, 'x'), ev(2, 'protected', -1, 'x'), ev(3, 'protected', -1, 'x')]), ['Finished copying ahead of the zone C cut'])
})

test('chunks keep their window, new ones take a free one, the rest is counted', () => {
  const a = placeChunks(undefined, 1, ['0a', '0b'])
  const b = placeChunks(a, 1, ['0b', '0c', '0d', '0e'])
  assert.equal(b.slots.indexOf('0b'), a.slots.indexOf('0b'))
  assert.deepEqual([b.slots.length, new Set(b.slots).size, b.extra.length], [3, 3, 1])
})

test('events become one plain line each, one per zone for a power cut', () => {
  let id = 0
  const ev = (time: number, event: string, node: number, detail: string): EventRec => ({ id: ++id, time, event, node, detail })
  const lines = logLines([
    ev(1, 'cut_scheduled', -1, 'id=4 zone=B in=15.0 duration=20.0'),
    ev(2, 'node_leaving', 3, 'lead=30.0'),
    ev(3, 'repair_done', 1, '1dc31533 from=6 seconds=0.030'),
    ev(4, 'protected', -1, 'seconds=0.091'),
    ev(5, 'power_off', 3, 'zone=B unprotected=0'),
    ev(5, 'power_off', 4, 'zone=B unprotected=0'),
    ev(9, 'power_on', 3, 'zone=B'),
    ev(9, 'power_on', 4, 'zone=B'),
    ev(10, 'file_stored', -1, 'name=my chunks=2 file.bin chunks=1'),
    ev(11, 'cut_removed', -1, 'id=4'),
    ev(12, 'power_off', 1, 'zone=A unprotected=2'),
  ].reverse(), (rank) => Math.floor((rank - 1) / 2))
  assert.deepEqual(lines.map((l) => l.text).reverse(), [
    'Planned a 20 s cut for zone B', 'Copied 1dc3 from node 6 to node 1', 'Finished copying ahead of the zone B cut',
    'Zone B went dark. Every chunk kept three copies elsewhere', 'Zone B has power again', 'Stored my chunks=2 file.bin as 1 chunk',
    'Removed the zone B cut', 'Zone A went dark. 2 chunks dropped below three copies',
  ])
})

test('sizes', () => {
  assert.deepEqual([3500000, 20 * 1048576, 512, 1048576, 0].map(size), ['3.34 MB', '20.0 MB', '1 KB', '1.0 MB', '0 KB'])
})
