import { useEffect, useState } from 'react'
import './App.css'

const API = 'http://localhost:8000'

// Phase 0 placeholder. The real dashboard (node grid, upload/download,
// crash node, power-cut schedule) is built in Phase 4.
function App() {
  const [status, setStatus] = useState('checking...')

  useEffect(() => {
    fetch(`${API}/health`)
      .then((r) => r.json())
      .then((d) => setStatus(d.status))
      .catch(() => setStatus('backend not reachable'))
  }, [])

  return (
    <main>
      <h1>ShardVault</h1>
      <p>Cloud storage that gets ready before the electricity goes.</p>
      <p>
        API status: <strong>{status}</strong>
      </p>
    </main>
  )
}

export default App
