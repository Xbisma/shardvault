import { useCallback, useEffect, useState } from 'react'
import './App.css'
import { ApiError, api } from './api'
import type { Act } from './act'
import { ConnectionBanner } from './components/ConnectionBanner'
import { CopiesChart } from './components/CopiesChart'
import { EventFeed } from './components/EventFeed'
import { FilesPanel } from './components/FilesPanel'
import { HealthPanel } from './components/HealthPanel'
import { PolicyBar } from './components/PolicyBar'
import { SchedulePanel } from './components/SchedulePanel'
import { ZoneGrid } from './components/ZoneGrid'
import type { FileInfo } from './types'
import { useSnapshot } from './useSnapshot'

interface Toast {
  id: number
  kind: 'ok' | 'warn' | 'bad'
  text: string
}

let toastId = 0

function App() {
  const { snapshot, link, history, events, refresh } = useSnapshot()
  const [toasts, setToasts] = useState<Toast[]>([])
  const [files, setFiles] = useState<FileInfo[]>([])

  const toast = useCallback((kind: Toast['kind'], text: string) => {
    const id = ++toastId
    setToasts((t) => [...t.slice(-3), { id, kind, text }])
    window.setTimeout(() => setToasts((t) => t.filter((x) => x.id !== id)), kind === 'bad' ? 8000 : 4000)
  }, [])

  const act: Act = useCallback(
    async (call, success) => {
      try {
        const r = await call
        if (success) {
          const text = typeof success === 'function' ? success(r) : success
          toast(text.startsWith('WARNING') ? 'warn' : 'ok', text)
        }
        refresh()
        return r
      } catch (e) {
        toast('bad', e instanceof ApiError || e instanceof Error ? e.message : String(e))
        return undefined
      }
    },
    [toast, refresh],
  )

  const loadFiles = useCallback(() => {
    api.files().then((r) => setFiles(r.files)).catch(() => undefined)
  }, [])

  // The file list changes only through uploads and deletes, so reload it when the counts move.
  const fileCount = snapshot?.counts.files
  const chunkCount = snapshot?.counts.chunks
  useEffect(() => {
    if (link === 'ok') loadFiles()
  }, [link, fileCount, chunkCount, loadFiles])

  return (
    <main>
      <header className="top">
        <h1>ShardVault</h1>
        <span className="muted">Cloud storage that gets ready before the electricity goes.</span>
      </header>
      <ConnectionBanner link={link} />
      {snapshot && (
        <>
          <PolicyBar snap={snapshot} act={act} />
          <ZoneGrid snap={snapshot} act={act} />
          <div className="columns">
            <div className="col">
              <SchedulePanel snap={snapshot} act={act} />
              <FilesPanel files={files} act={act} onChanged={loadFiles} />
            </div>
            <div className="col">
              <HealthPanel snap={snapshot} />
              <CopiesChart history={history} />
              <EventFeed events={events} />
            </div>
          </div>
        </>
      )}
      <div className="toasts" aria-live="polite">
        {toasts.map((t) => (
          <div key={t.id} className={`toast ${t.kind}`}>{t.text}</div>
        ))}
      </div>
    </main>
  )
}

export default App
