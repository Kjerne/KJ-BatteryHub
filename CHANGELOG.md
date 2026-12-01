# Changelog

What changed in each KJ-BatteryHub release. The release workflow copies a version's section into its GitHub
release, so every version tag needs a section here, headed `## <version>`. Changes made in the original
BatteryHub are listed in its own releases.

## 1.3.5 (2026-12-01)

- **Logitech:** a late answer from a mouse falling asleep can no longer be taken for the next answer and make
  the level jump (requests take turns between four software ids).
- **Fantech Raigor III:** no more false 64 %. That byte is the receiver's link flag, so the mouse now shows `?`
  while linked and as disconnected while it is off.
- **Steam Controller:** a controller switched off behind its wireless adapter now counts as disconnected
  instead of keeping its last level dimmed.
- **Xbox Wireless Headset** on the Xbox Wireless Adapter: read from Windows' GameInput, or from the headset's
  own status messages when Windows gives nothing. Not tried on hardware here.
- **New devices** (most not tried on hardware here): HATOR Pulsar 3 Ultra / PRO and Quasar 3WL, Ninjutso
  Sora V3, Genesis Zircon 660 / 660 Pro / 500 G2, Areson 25A7:FA59 / FA3F, AULA Kunlun X5 mouse, MCHOSE G98
  V2 / G98 Pro receiver (41E4:2004), CAROTMAS Mars68 PRO on its cable, Jabra Link 390 dongles, SteelSeries
  1038:22AB.
- **Fixes:** VGN Dragonfly 3 Pro (391D:1A03) receivers that answer in the AJ139 frame form are read. VGN
  Beiying keyboards and AJAZZ mice no longer take our own request, read back, for a 0 % reply. The AJAZZ
  "G300" is named Red Square Airox SE.

## 1.3.4 (2026-11-30)

- **Device dashboard:** Settings > Devices > *Device dashboard...*, or *View in dashboard...* in a device's *...*
  menu. Per device: drain rate, estimated full-charge runtime, battery health (where the device reports its
  capacity), each battery of devices with several, a 7-day trend and recent charging sessions; plus a comparison
  of all devices and the charging history.
- **Smarter alerts** (Settings > Alerts): *Notify when fully charged*, and *Warn again at 10% and 5%* after the
  low battery alert (both on by default).
- **Per-device options** in a device's *...* menu: *Red at or below* (when its level turns red), *Custom icon...*
  (your own picture instead of the device symbol), *Join with ...* (two connections of one device, e.g. a
  keyboard's Bluetooth and 2.4 GHz, shown as one with one history), *Battery only* (no history, statistics or
  forecast) and *Reset measurements...*.
- **Device support settings** (Settings > Devices):
  - *Try to read unknown devices (experimental)*: unclaimed devices with the exact layout of a known protocol
    family are tried with it. Off by default.
  - *Headset controls (HeadsetControl)*: lights, sidetone, auto power-off, voice prompts and equalizer presets
    for headsets HeadsetControl supports, in the headset's *...* menu. Nothing is sent unless you pick one.
  - *Disconnect idle Bluetooth controllers* after 10 to 60 minutes without input (they stay paired). Off by
    default; single controllers can be kept connected from their *...* menu.
- **Quicker and steadier readings:** devices that announce themselves (e.g. a Logitech mouse switched on behind
  its receiver) show up right away instead of at the next check; a missed reading is retried once, and a device
  is only dimmed after two missed checks, so levels no longer blink.
- **Taskbar:** *Next to the taskbar apps*, *Height on the taskbar* (up or down in 5 px steps), *Switch to the
  ring style when there is no room*, and *Also on DisplayFusion taskbars* (shown while DisplayFusion runs). Ring
  style keeps brand colours and their glow, and *Show connection icons* now marks Bluetooth and USB cable too.
- **Hover card:** takes the taskbar's accent colour while *Show accent colour on Start and taskbar* is on, and
  shows *Time since charge* and *Awake time* when those are turned on. *Show time to empty in the menu and
  tooltips* moved to Settings > Taskbar.
- **Coarse levels** ("Full", "Medium") show as a letter on tray icons, never as a made-up number.
- **Report a bug...** (Settings > General) opens this fork's bug form on GitHub with the version, Windows version
  and device list filled in. Nothing is sent until you submit it there.
- **Panel:** minimize (*_*) and close (*X*) buttons in the top right. Close asks first: *Yes*, *Minimize only*
  or *No*.
- **Dialogs in the panel's dark look** instead of the light Windows ones (questions, update messages, history
  and rename notices).
- **New languages:** Romanian, Dutch, Indonesian and Czech; Portuguese (Brazil) and Hebrew completed.
- **Command line:** `--events` prints the push events wireless receivers send, `--trace` logs every check to
  `%TEMP%\kj-batteryhub-trace.log`, `--report-bug` opens the bug form.
- **New and improved devices:**
  - Logitech: G435 on the older 0ACB dongle and the Jieli receiver (estimate calibrated over Bluetooth), G735,
    G PRO X 2 / G522 / ASTRO A20 X (Centurion), G321.
  - Razer Barracuda X (2021 and 2022, fewer queries), Kraken V3 Pro. HyperX Cloud II Wireless (Kingston), Cloud
    Stinger 2 Wireless (no more receiver disconnects). ROCCAT Syn Max Air. AKG N9 Hybrid. NZXT Lift Elite.
    Sony PULSE 3D, Gold and Platinum. SteelSeries Prime Mini Wireless, Arctis Nova Pro Omni. Moto Buds.
  - Keychron: K8 Max over the Keychron Link, mice on the Link-KM receiver (e.g. M6), TurboLink 8K, G6 HE 8K.
  - Corsair: every device on a receiver is found, and mice are no longer named after the receiver.
  - VXE V1, Havit H2039BG, MCHOSE X9 / V9 Turbo+, ATK N9 V2 headsets; MCHOSE V9 PRO stays listed while idle.
  - Keyboards: about 25 more on the SONiX driver (ATK, CIDOO, Zoom, Meletrix, NuPhy Halo75 V2, EPOMAKER, REKT,
    MSI FORGE GK600 and more), MCHOSE Mix 87-III, AJAZZ AK820 MAX, AULA F87 Pro V2C, AJAZZ AJ139 V3 MC and
    AJ159NL P (NearLink), AJAZZ AJ200 / AJ200P, Lofree Flow2.
  - Mice: Endorfy Viro, Liv Plus and Celeris 1800, iRocks M31R, HECATE G5 Max, HATOR Quasar 3, VGN Dragonfly
    Turbo, FNATIC BOLT, EWEADN X23 Pro and more S7 / S9 ids, Attack Shark X8 SE and other Xenta models (Ardor
    brand colour), Rapoo 24AE:1214, Pulsar 1K dongle and B4 fixes, Rongyuan 3151:402D stays listed while asleep,
    Machenike read more reliably.
  - Controllers: 8BitDo 2DC8:3106, MOJHON gamepads; PlayStation pads in DS4 mode no longer show a fake 5%.
  - QCY H3 Pro through Windows' battery reporting.

## 1.3.3 (2026-11-28)

- **Brand colors in the panel:** with *Brand colors* on, the Devices tab draws each device's icon (with its glow)
  and level mark in its brand color, the History tab its latest level, and the hover card's icon glows too.
- **Your own color for any device:** right-click it on the Devices tab (or its *...* button) and choose
  *Choose color...*; it is used on the taskbar, tray icon, card and panel, with or without *Brand colors*. Very dark
  or very light picks are adjusted so they stay readable. *Reset color* goes back; *Forget device* removes it.
- **Glow strength:** *Glow behind colored icons* (Settings > Taskbar) goes from Off through Soft, Normal (as
  before), Strong and Very strong.
- **Windhawk (experimental):** where Windhawk is installed, Settings > Taskbar lists its turned-on taskbar mods
  and has *Follow taskbar mods that move the clock* (on by default): on a Windows 11 taskbar the clock's own
  position is read with UI Automation, so a tray moved by a mod such as Windows 11 Taskbar Styler no longer ends
  up under the strip. The app only reads Windhawk's mod list; it changes nothing there.
- **Keychron / Lemokey mice on receivers with vendor id 362D** are now tried with the same Launcher protocols as
  Keychron's own 3434 receivers (hardware untested).
- **Rapoo VT7 Max V2 and VT7 V2** show their model name.

## 1.3.2 (2026-11-26)

- **Export CSV** on the History tab saves the shown period of a device's readings (UTC and local time,
  percent, charging), ready for Excel or LibreOffice.
- **History tab tidied:** the device options are a *...* button next to the device buttons, *Custom...* sits with
  the other periods, and the links below the chart are Export CSV, Open in a window and Clear device history.
- **HeadsetControl is optional in Setup** (ticked by default). It reads the battery of more headsets, for example
  Logitech G, SteelSeries Arctis, Corsair Void and HyperX Cloud. To add it later, run Setup again and tick it;
  updates keep your choice.
- Settings > General no longer has the buttons for the original project's sponsor and GitHub pages (the About
  text and README still credit it). This fork can be sponsored at github.com/sponsors/Kjerne.
- Smaller exe: phrases the app no longer uses were removed from every built-in language.

## 1.3.1 (2026-11-24)

- **ATK A9 Plus on its USB cable:** the mouse is now found in wired mode, not only on its 2.4 GHz / NearLink
  dongle. Cable and dongle show as one entry, with the charging mark while it is plugged in.
- **AULA keyboards on the cable (F99 Pro, F75, F87, F68):** the battery level no longer sticks at 17 % in wired
  mode. The level is read with AULA's own wired query and the keyboard shows as charging.

## 1.3.0 (2026-11-24)

- **New name everywhere: KJ-BatteryHub.** The exe is `KJ-BatteryHub.exe`, the installer
  `KJ-BatteryHub-Setup-<version>.exe` and the portable zip `KJ-BatteryHub-<version>-portable.zip`. The app now
  installs to a `KJ-BatteryHub` folder and keeps its data in `%LOCALAPPDATA%\KJ-BatteryHub`,
  `%APPDATA%\KJ-BatteryHub` and `HKCU\Software\KJ-BatteryHub`. On its first start it copies your settings,
  battery history and own translations from the old `WirelessBattery` locations (the old copies stay as a
  backup), and the installer moves the old installation and its startup entry. **Updating from 1.2.x:** the
  in-app updater cannot find this version, so download the installer from the release page once.
  `status.json` moved too: point status-bar scripts at `%LOCALAPPDATA%\KJ-BatteryHub\status.json` (the YASB
  script in `docs/` looks in both places).
- **New installer options:** check for updates automatically, and a desktop shortcut (off by default), next to
  starting with Windows.
- **Linux downloads:** every release now has `.deb`, `.rpm` and `.tar.gz` packages (`kj-batteryhub`), listed in
  `SHA256SUMS.txt`. They replace the older `wireless-device-battery-monitor` package and copy its settings.
- **History tab:** charging shows as a green dashed line instead of a gap, stretches without readings as a
  faint dotted line, the time axis shows hours, weekdays or dates, a period longer than the device's history
  starts at its first reading, and hovering the chart shows the level and time of a reading. *Used* (total
  drain) and *Charged* (how many charges) replace *Change*, which only compared the first and last reading.
  Cards without data show a dash instead of "2013".
- **Sharper text:** the panel and history window draw Segoe UI with ClearType, like the rest of Windows.
- **Smaller and lighter:** the exe went from 2.7 MB to 1.9 MB, and the built-in translations are no longer copied
  into memory at startup (only the language in use is).

## 1.2.1 (2026-11-23)

- **Keep battery history for 30 days, 90 days, 1 year or all time** (Settings > Devices). New installs keep
  90 days. If you already have older history, it stays on All time, so updating never deletes readings.
  Choosing a shorter period asks first and says how many readings it deletes.
- **No more swapping places with other taskbar widgets** (for example F1DockTimers' countdown): a widget
  outside the strip no longer pushes it, and the strip waits 4 seconds before moving into a gap toward the
  clock, so two apps docking at the same moment settle instead of leapfrogging.
- **Auto-hide taskbar on a second monitor:** the strip no longer covers the clock for a few seconds each time
  the taskbar slides in.
- **Request support for a device** now opens a filled-in issue on this fork's GitHub page in your browser,
  instead of sending to the original project's request site. The app itself sends nothing.
- **Tabs look clickable:** unselected tabs, settings pages, periods and device buttons now have an outline,
  like the drop-down fields, and a little more space between them.
- **One typeface:** the panel, card and history window use Segoe UI throughout. Noto Sans drawn by Windows'
  GDI came out with uneven letters at small sizes (for example the About text).
- **Linux build fixed:** six drivers the Linux port uses (Zebronics, Keychron, Lamzu, Aula, Ninjutso, Rapoo)
  were missing from its build, so Linux packages failed to link.
- New README taskbar picture, made by `scripts/strip-screenshot.py` (`BatteryHub.exe --demo --strip-shot`).

## 1.2.0 (2026-11-22)

- **A panel instead of the menu**, in the same look as the maintainer's F1DockTimers app. A click (left or
  right) on the taskbar strip or a tray icon opens it. **Devices:** level, state, connection and time to empty
  for each device; click one for its history, right-click it (or its *...* button) to show or hide it, move
  it, rename it, set its battery alert or forget it. **History:** the history viewer inside the panel, with
  buttons for three devices and a list for the rest. **Settings:** everything the menu had, on four pages,
  saving the same settings as before. Esc or a click elsewhere closes it; the pin keeps it open.
- **Forget device:** removes an old device's battery history, own name, place and alert, and hides it.
- The hover card and the larger history window use the panel's colours and the built-in Noto Sans typeface.
- The app calls itself **KJ-BatteryHub**: panel, tooltips, the exe's details (publisher Kjerne) and the installer
  (Start menu shortcut, Apps list). Settings > General > About links to this fork and to the original BatteryHub.
  The exe keeps its name, BatteryHub.exe, so updates and the startup entry keep working.
- **README rewritten for this fork:** what it changes, how updates work, and how to install it over the
  official BatteryHub. Donation, Discord and other links that belonged to the original project are gone.
- The button in Settings is now **Support the original project...**, and the README has a section about supporting
  the original project.
- The repository page no longer shows the original project's Sponsor button, and releases no longer post to
  the original project's Discord.

## 1.1.2 (2026-11-22)

- **Updates come from this fork:** *Check for updates* installs only KJ-BatteryHub releases signed with this
  fork's own key, never the official BatteryHub (which keeps only 30 days of history).
- Installer and portable zip, built by GitHub like the original project's, with HeadsetControl included.

## 1.1.1 (2026-11-22)

First release of the fork.

- **Battery history is kept for the device's lifetime.** The last 30 days keep every reading; older readings
  are thinned to the lowest and highest level per 6 hours, and readings older than a year to one pair per day.
- **History window:** a button per device, Last year, All time and Custom periods, dates under the chart, and
  the size of the saved history.
- **Left-click a device** on the taskbar or its tray icon to open its history (an option, on by default), and
  *Battery history...* in the main menu.
- **Hover card:** *Card chart period* setting (24 hours to 30 days, default 30), one time scale around "Now",
  and a "Click for full history" hint.
- **Tidier menu:** shorter device lines, details in each device's submenu, and receivers named the same way
  for every brand.
- One separator after *Display settings* instead of two.
