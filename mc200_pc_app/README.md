# Mercusys MC200 (EU V1) — Lokalny Panel PC (MVP)

Lokalna aplikacja w Pythonie oparta o `python-kasa` (`SmartCamDevice`) oraz `FastAPI` działająca wyłącznie na `127.0.0.1:8000`.

## Uruchomienie na Windows 11 (PowerShell)

```powershell
cd mc200_pc_app
python -m venv .venv
.\.venv\Scripts\Activate.ps1
pip install -r requirements.txt
uvicorn app.api:app --host 127.0.0.1 --port 8000
```

Następnie otwórz w przeglądarce: `http://127.0.0.1:8000`

## Zabezpieczenia
- Brak hasła zapisanego na stałe w kodzie źródłowym.
- Pojedyncza sesja `stok` współdzielona między zapytaniami (bez ponownego logowania przy każdym wywołaniu).
- *Circuit breaker* na `max_time=10`: natychmiastowe zatrzymanie po pierwszym błędzie uwierzytelnienia, brak automatycznych pętli retry.
- Wymagane jawne potwierdzenie przed każdą operacją zapisu (`WRITE`) i blokada metod `firmware`/`upgrade`.
- Automatyczne maskowanie haseł, `stok`, `cnonce` i kluczy Wi-Fi w logach (`logs/session_*.jsonl`).
