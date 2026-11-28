# tipply-streamelements-bridge

Plugin do **OBS Studio** przekazujący donejty z **Tipply.pl** do **StreamElements**.

## Skąd wziąć dane?
1. **StreamElements (`Account ID` oraz `JWT Token`):**
   - Zaloguj się na [streamelements.com](https://streamelements.com).
   - Kliknij awatar w prawym górnym rogu → **My account** → **Channels**.
   - Skopiuj **Account ID** oraz **JWT Token**.
2. **Tipply (`Link do widgetu Tipply`):**
   - W panelu Tipply skopiuj link do widgetu alertów (ten sam, który wklejasz w OBS).

## Instalacja (Windows)
1. Pobierz instalator `.exe` z zakładki **Releases**.
2. Po zainstalowaniu uruchom OBS Studio - panel pojawi się w **Panele → Tipply -> StreamElements**.

Konfiguracja zapisuje się lokalnie w katalogu konfiguracyjnym pluginu OBS (`%APPDATA%\obs-studio\plugin_config\tipply-streamelements-bridge\config.json`).

## Bezpieczeństwo, prywatność i ograniczenia
- **Ochrona tokenu JWT:** Token JWT jest szyfrowany przy użyciu Windows DPAPI i powiązany z bieżącym kontem użytkownika systemu Windows.
- **Nieoficjalne API Tipply:** Plugin łączy się ze strumieniem SSE widgetu Tipply (`tipply.pl` / `events.tipply.pl`), wysyłając nagłówki `Origin` i `Referer` widgetu Tipply. Jest to nieoficjalna integracja - może przestać działać w razie zmian po stronie Tipply.

---
Autor: **mvjlo** (2026) · Licencja: [GPL-3.0](LICENSE)
