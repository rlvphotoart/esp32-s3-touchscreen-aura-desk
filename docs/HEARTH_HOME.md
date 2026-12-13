# Hearth Home — a hallway firmware for the same board

Hearth Home is a second, independent firmware for the Jingcai / Guition ESP32-4848S040C board that runs AURA Desk. Where AURA is a desk dashboard, Hearth is built to hang by the front door: what to bring for the weather, the drive to work, a household list, and a watch over the home internet.

It reuses AURA's proven foundations — board initialisation, the high-performance SDK, the OTA partition layout with rollback, the local HTTPS companion with pairing, and the Wi-Fi/settings storage — so switching between the two firmwares keeps your Wi-Fi and display settings.

**Current version: 1.0.4** · Source: [`firmware/HearthHome`](../firmware/HearthHome) · English interface · dark theme

| Door | House | Network |
| --- | --- | --- |
| ![Door screen](../artifacts/hearth-1.0.4/door.png) | ![House screen with bills, reminders and bins](../artifacts/hearth-1.0.4/house_due.png) | ![Network screen with 24-hour availability](../artifacts/hearth-1.0.4/network.png) |

| Devices | Guest Wi-Fi | Night, during an outage |
| --- | --- | --- |
| ![Devices on the network](../artifacts/hearth-1.0.4/devices.png) | ![Guest Wi-Fi QR code](../artifacts/hearth-1.0.4/guest_qr.png) | ![Door screen at night with an internet outage](../artifacts/hearth-1.0.4/door_night_outage.png) |

The images are rendered on a computer from the release's real LVGL source with fixture data (sample names, addresses and a sample guest password) using `scripts/render_hearth_ui.sh`. They are not photographs of the panel.

## What it does

### Door (the start screen)
- Clock, date and current weather (Open-Meteo) with plain advice chips: **Umbrella**, **Jacket / Warm coat**, **Icy roads**, **Snow boots**, **Windy**, **Poor air**, **Take water**. Rain advice uses the highest hourly rain probability over the next six hours.
- **Drive time** to a saved destination with distance and the arrival time if you leave now. This is a typical drive from OpenStreetMap routing, **without live traffic**.
- **Before you go** checklist (keys, wallet, phone…, up to eight items) that resets every morning at 04:00.
- A status strip: internet state or new devices on the left, and what is due today or which bin goes out tonight on the right.

### House
- **Due**: reminders, bills and bin collections with colour-coded dates and a **Done** button.
  - *Every N days* restarts from the day you tick it (plants, filters).
  - *Monthly* and *weekly* items keep their calendar date; paying a bill early closes that month.
  - *Bins* follow the calendar, never go overdue, and say "put it out tonight" the evening before.
- **Shopping** and **To-do** lists with an on-screen keyboard for quick adds.

### Network
- Internet reachability checked every 20 seconds (TCP connect to public resolvers), with 24-hour and 7-day availability, an hourly chart and an outage log that separates *Wi-Fi lost* from *internet unreachable*.
- **Download speed** measured by the display itself (Cloudflare, every six hours or on demand). It shows what that spot in the house gets over 2.4 GHz Wi-Fi, usually below the line speed.
- **Devices** found by ARP on the local /24, flagged **New** when they were not present in the first scan. Name them from the browser.
- **Guest Wi-Fi** QR code so visitors can join with their camera.

### Night mode and display
Nearly dark from 23:00 to 06:00 until touched; optional always-on; brightness.

### Browser companion
Open the address shown under **Settings → Browser companion**, enter the six-digit code, and manage lists, reminders, bills and bins, the door checklist, the commute, device names, the guest network, display settings, Wi-Fi and firmware updates. A paired browser stays paired across updates and restarts (not across a power loss) for up to the usual session lifetime.

## Data and privacy
- Household data is stored on the device in `/hub.json`; network history in `/net.json` (LittleFS `storage` partition). Settings stay in the same NVS namespace as AURA.
- Outbound requests: Open-Meteo (weather, air), Nominatim (place search), OSRM servers (routing), Cloudflare (speed test). Device discovery never leaves the local network.
- The browser companion is local HTTPS only, uses the device's own certificate, and requires the pairing code.

## Installing

**From AURA Desk (no cable):** open AURA's browser page, go to the firmware update card and upload `HearthHome.ino.bin` from the [release](https://github.com/rlvphotoart/esp32-s3-touchscreen-aura-desk/releases). The device verifies the image, restarts into Hearth and confirms itself after its startup checks; a failed start rolls back automatically.

**Over USB (macOS):** `scripts/flash_hearth_usb_mac.sh path/to/HearthHome.ino.bin`. It writes the application into both OTA slots and leaves NVS and storage untouched.

**Back to AURA:** upload an AURA `AuraDesk.ino.bin` from Hearth's firmware card (both firmwares accept each other's application images), or restore the full flash backup described in [RECOVERY.md](RECOVERY.md).

## Building
`scripts/build_hearth.sh` uses the same pinned toolchain as AURA ([FIRMWARE_BUILD.md](FIRMWARE_BUILD.md)), runs the household logic tests in `tests/hearth/` on the host first, and writes `releases/hearth-home-<version>/HearthHome.ino.bin` with `SHA256SUMS`. Arduino's merged image is deleted because it assumes the default partition layout.

`scripts/render_hearth_ui.sh` renders all screens on the host from the real UI source.

## Known limits
- **Routing and TLS 1.3.** The pinned SDK supports TLS 1.2 only. The public OSRM servers answer the display's TLS 1.2 handshake with a fatal alert (mbedTLS −0x7780). The browser companion therefore geocodes and routes once when you save the commute and stores the result on the display; the display retries on its own every six hours. Because the route has no live traffic, it changes only when the addresses change.
- **Commute start point** is the weather city's centre until a street address is entered.
- **Speed test** needs about 60 KB of free internal RAM; it waits while a browser session is open and retries every five minutes.
- **Device discovery** sees devices that answer ARP; sleeping phones may be missed in a single scan. Larger subnets are scanned only in the display's own /24.
- **No speaker** is confirmed on this board, so alerts are visual.

## Validation (12–13 December 2026, physical board)
- Installed over Wi-Fi from AURA Desk 1.0.7; booted, rejoined the router with the saved AURA settings and passed the rollback window.
- Live via the browser companion on 1.0.4: pairing and session persistence across an update; household data in status; list add/remove round trip; weather and air quality; commute saved from the browser (Bucharest → Renault Technologie Roumanie, Titu: 64 min, 68 km); network monitoring, outage log, and ARP discovery of the router plus five devices with stored addresses for offline ones.
- Host: household scheduling tests (calendar conversion 1999–2100, month-end clamping, every-N-days restarts, bi-weekly bins, validation, UTF-8 truncation, daily checklist reset) and rendering of all 17 screen states.
- Not yet verified on the device: a completed speed test under 1.0.4, guest-QR scanning with a phone, and night dimming over a full night.

## Version history
- **1.0.4** — The browser computes and stores the commute route (TLS 1.3-only routing servers); a stored route survives restarts and is retried gently.
- **1.0.3** — Paired browsers survive software restarts; TLS failures report the mbedTLS code and free RAM.
- **1.0.2** — Household data included in status and edit replies; offline devices keep their IP; internet indicator follows the network guardian; broader TLS retry; device-scan scratch memory moved to PSRAM; second routing provider.
- **1.0.1** — Fixed the session cookie parser so pairing persists beyond the first request.
- **1.0.0** — First release: Door, House, Network, Settings, browser companion.
