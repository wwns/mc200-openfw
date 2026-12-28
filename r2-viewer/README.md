# OpenFW R2 Viewer & Live WSS Tunnel (Cloudflare Worker)

Zewnętrzna przeglądarka nagrań MP4/snapshotów z bucketa **Cloudflare R2** oraz **podgląd na żywo + PTZ przez tunel WebSocket (`WSS`)** bez VPN i bez otwierania portów na routerze.

## Wdrożenie

1. Zaloguj się do Wranglera:
   ```bash
   cd r2-viewer
   npx wrangler login
   ```
2. Ustaw sekrety po stronie Cloudflare:
   - `VIEWER_PIN` — hasło/PIN do logowania w przeglądarce:
     ```bash
     npx wrangler secret put VIEWER_PIN
     ```
   - `CAM_TOKEN` — sekretny token dla kamery (wpisywany w panelu kamery w polu **Tunnel Token**):
     ```bash
     npx wrangler secret put CAM_TOKEN
     ```
3. Wdróż Worker (razem z Durable Object `CamBridge`):
   ```bash
   npx wrangler deploy
   ```
4. W panelu WWW kamery (**SD i R2 → Zdalny podgląd na żywo**) włącz **Tunel WSS**, wpisz:
   - **Tunnel URL:** `wss://mc200-r2-viewer.<twoja-subdomena>.workers.dev/ws/cam`
   - **Tunnel Token:** taki sam jak ustawiony w `CAM_TOKEN`
   - Kliknij **Zapisz i zastosuj**.

*(Uwaga przy wdrożeniu z GitHuba w panelu Cloudflare: ustaw **Root directory** na `/r2-viewer`, aby Cloudflare wczytało `wrangler.toml` i utworzyło Durable Object `CamBridge`.)*
