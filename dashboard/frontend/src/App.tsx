import { useCallback, useEffect, useState } from 'react'
import { api } from './api'
import { City } from './components/City'
import { CopiesRoom, CutsRoom, FilesRoom, LogRoom, Totals } from './components/Rooms'
import type { CutForm } from './components/Rooms'
import type { Snapshot } from './types'
import { useFlights, useWorld } from './useWorld'
import { ZONES, worldAt } from './world'
import type { Data } from './world'

// Shown until the first snapshot arrives: six dark houses.
const NOTHING: Data = {
  at: 0, files: [], chunks: new Map(), windows: [],
  snap: {
    time: 0, wall: 0, precopy: true, lead: 30, zones: [], cuts: [], counts: { files: 0, chunks: 0 }, last_event_id: 0,
    nodes: [1, 2, 3, 4, 5, 6].map((rank) => ({
      rank, zone: ZONES[Math.floor((rank - 1) / 2)], state: 'dead', heartbeat_age: 0, chunks: 0, mb: 0, crashed: false, power_off: false,
    })),
    health: {
      nodes_up: 0, nodes_staying: 0, desired_copies: 3, histogram: { full: 0, two: 0, one: 0, zero: 0 },
      repairs: { in_flight: 0, done: 0, failed: 0 }, below_target: 0, protection: { state: 'idle', seconds: null, unprotected: 0 },
      precopied: { copies: 0, mb: 0 }, last_cut_unprotected: 0, trimmed: 0,
      chunk_seconds: { below_full: 0, at_risk: 0, unavailable: 0 }, last_recovery: null,
    },
  } satisfies Snapshot,
}

export default function App() {
  const { data: loaded, link, history, events, refresh } = useWorld()
  const data = loaded ?? NOTHING
  const w = worldAt(data, 0) // the rooms move once per second; the city and the board have their own clock
  const flights = useFlights(events, data.snap.time)
  const copying = flights.length > 0 || data.snap.health.repairs.in_flight > 0

  const [selected, setSelected] = useState<string | null>(null) // file shown in the city
  const [hot, setHot] = useState<string | null>(null) // chunk under the mouse
  const [form, setForm] = useState<CutForm>({ z: 2, at: '45', dur: '20' })
  const [notice, setNotice] = useState('')
  useEffect(() => {
    if (!notice) return
    const id = window.setTimeout(() => setNotice(''), 7000)
    return () => window.clearTimeout(id)
  }, [notice])

  // Runs an API call, shows what went wrong, and asks for a fresh snapshot at once.
  const act = useCallback(async (call: Promise<unknown>) => {
    let ok = true
    try {
      const reply = (await call) as { warning?: string } | null
      setNotice(reply?.warning ? 'Careful: with this plan all three zones are dark at the same time.' : '')
    } catch (err) {
      ok = false
      setNotice(`That did not work: ${err instanceof Error ? err.message : String(err)}`)
    }
    refresh()
    return ok
  }, [refresh])

  const plan = async (z: number, startsIn: number, duration: number): Promise<string> => {
    if (!(startsIn >= 1) || !(duration >= 1)) return 'Enter at least 1 second for the start and the length.'
    const gone = Math.max(0, performance.now() - data.at) / 1000
    if (worldAt(data, gone).cuts.some((c) => c.z === z && c.state !== 'done' && startsIn < c.endsIn && startsIn + duration > c.startsIn))
      return `Zone ${ZONES[z]} already has a cut then. Pick another time.`
    await act(api.addCut({ zone: ZONES[z], in_s: startsIn, duration_s: duration }))
    return ''
  }
  const planFromSky = async (z: number, startsIn: number) => {
    const problem = await plan(z, startsIn, Math.max(1, Number(form.dur) || 20))
    if (problem) setNotice(problem)
  }

  // Back to a calm city: every node up, every zone powered, no cuts, copying on. The files stay.
  const restart = () => void act((async () => {
    for (const n of w.nodes) if (n.crashed) await api.restore(n.rank)
    for (const c of w.cuts) await api.removeCut(c.id)
    await api.settings(w.pre ? { lead_s: 30 } : { precopy: true, lead_s: 30 })
    setSelected(null)
    setForm({ z: 2, at: '45', dur: '20' })
  })())

  const file = w.files.find((f) => f.name === selected)
  return (
    <div className="sv">
      <City
        data={data} link={link} flights={flights} copying={copying} lit={hot ? [hot] : file ? file.chunk_ids : null}
        setHot={setHot} act={act} planCut={(z, s) => void planFromSky(z, s)} restart={restart}
      />
      <div className="ground">
        <svg className="layers" aria-hidden="true" viewBox="0 0 1440 1600" preserveAspectRatio="none">
          <path d="M0 0H1440V120Q1200 170 960 130T480 150T0 118Z" fill="#46303a" />
          <path d="M0 118Q240 180 480 150T960 130T1440 120V420Q1180 480 900 440T380 470T0 430Z" fill="#392733" />
          <path d="M0 900Q300 850 620 905T1120 890T1440 915V1220Q1100 1270 760 1215T0 1240Z" fill="#251a25" />
          <path d="M0 1240Q400 1190 760 1215T1440 1220V1600H0Z" fill="#1d151f" />
        </svg>
        <div className="stones" aria-hidden="true" />
        <div className="pipes" aria-hidden="true">
          <div className="axis wide" />
          <div className="thirds">
            {ZONES.map((name, z) => <div key={name}><div className="riser" /><div className={w.power[z] ? 'pulse flow' : 'pulse'} /><div className="clamp" /></div>)}
          </div>
          <div className="bus" />
          <div className={w.power.some(Boolean) ? 'bus-pulse flowx' : 'bus-pulse'} />
          <div className="drain" style={{ left: '28%' }} />
          <div className="drain" style={{ left: '75.6%' }} />
        </div>
        <div className="under">
          <FilesRoom w={w} turning={flights.length > 0} selected={selected} setSelected={setSelected} hot={hot} setHot={setHot} refresh={refresh} />
          <CopiesRoom w={w} history={history} />
          <CutsRoom data={data} live={link === 'ok'} form={form} setForm={setForm} plan={plan} act={act} />
          <LogRoom events={events} w={w} />
          <Totals health={data.snap.health} />
        </div>
      </div>
      {notice && <p className="notice" role="alert">{notice}</p>}
    </div>
  )
}
