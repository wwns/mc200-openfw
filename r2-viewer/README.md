# OpenFW R2 Viewer (Cloudflare Worker)

Zewnętrzna przeglądarka nagrań MP4 i snapshotów z bucketa **Cloudflare R2** — działa z dowolnego miejsca na świecie, nawet gdy kamera jest offline lub za NAT.

## Wdrożenie w 3 krokach

1. Zainstaluj / zaloguj Wranglera:
   ```bash
   cd r2-viewer
   npx wrangler login
   ```
2. Ustaw nazwę bucketa w `wrangler.toml` (`bucket_name`, domyślnie `mc200-nagrania`) oraz ustaw hasło/PIN dostępu (sekret po stronie Cloudflare):
   ```bash
   npx wrangler secret put VIEWER_PIN
   ```
3. Wdróż Worker:
   ```bash
   npx wrangler deploy
   ```

Po wdrożeniu Wrangler wyświetli adres `https://mc200-r2-viewer.<twoja-subdomena>.workers.dev`.
