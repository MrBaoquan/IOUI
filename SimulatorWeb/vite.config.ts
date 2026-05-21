/// <reference types="vitest" />
import { defineConfig } from 'vite';
import vue from '@vitejs/plugin-vue';

export default defineConfig({
  plugins: [vue()],
  build: {
    outDir: '../Config/Simulator/web',
    emptyOutDir: true,
    rollupOptions: {
      output: {
        manualChunks: {
          // Split litegraph into its own chunk so the dynamic import in
          // src/blueprint.ts produces a clean code-split boundary.
          litegraph: ['litegraph.js'],
        },
      },
    },
  },
  server: {
    host: '127.0.0.1',
    port: 5173,
  },
  test: {
    environment: 'jsdom',
    include: ['src/**/*.test.ts'],
    globals: false,
  },
});
