import react from '@vitejs/plugin-react'
import { defineConfig } from 'vite'

// The browser talks to /api; Vite forwards it to FastAPI (no CORS needed in development).
export default defineConfig({
  plugins: [react()],
  server: {
    proxy: {
      '/api': {
        target: 'http://127.0.0.1:8000',
        changeOrigin: true,
        rewrite: (path) => path.replace(/^\/api/, ''),
        // big uploads and downloads can take a while
        timeout: 0,
        proxyTimeout: 0,
      },
    },
  },
})
