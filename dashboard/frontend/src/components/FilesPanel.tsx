import { useRef, useState } from 'react'
import { api, uploadFile } from '../api'
import type { Act } from '../act'
import type { FileInfo } from '../types'

export function FilesPanel({ files, act, onChanged }: { files: FileInfo[]; act: Act; onChanged: () => void }) {
  const input = useRef<HTMLInputElement>(null)
  const [progress, setProgress] = useState<number | null>(null)

  const upload = async () => {
    const f = input.current?.files?.[0]
    if (!f) return
    setProgress(0)
    await act(uploadFile(f, setProgress), (r) => `Stored '${f.name}' (${r.chunks} chunks, ${r.seconds.toFixed(1)} s)`)
    setProgress(null)
    if (input.current) input.current.value = ''
    onChanged()
  }

  return (
    <section className="panel">
      <h2>Files</h2>
      <div className="row">
        <input ref={input} type="file" disabled={progress !== null} />
        <button onClick={upload} disabled={progress !== null}>Upload</button>
      </div>
      {progress !== null && (
        <div className="progress" title={progress < 1 ? 'sending to the API' : 'the coordinator is storing the chunks'}>
          <div style={{ width: `${Math.round(progress * 100)}%` }} />
          <span>{progress < 1 ? `${Math.round(progress * 100)} %` : 'storing...'}</span>
        </div>
      )}
      {files.length === 0 ? (
        <p className="muted">No files stored.</p>
      ) : (
        <table>
          <thead>
            <tr><th>name</th><th>size</th><th>chunks</th><th>ver</th><th /></tr>
          </thead>
          <tbody>
            {files.map((f) => (
              <tr key={f.name}>
                <td>{f.name}</td>
                <td>{(f.size / 1048576).toFixed(2)} MB</td>
                <td>{f.chunks}</td>
                <td>{f.version}</td>
                <td className="actions">
                  <a className="button" href={api.downloadUrl(f.name)} download={f.name}>Download</a>
                  <button
                    className="danger"
                    onClick={() => {
                      if (window.confirm(`Delete '${f.name}'?`)) void act(api.deleteFile(f.name), `Deleted '${f.name}'`).then(onChanged)
                    }}
                  >
                    Delete
                  </button>
                </td>
              </tr>
            ))}
          </tbody>
        </table>
      )}
    </section>
  )
}
