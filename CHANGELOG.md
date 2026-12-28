# Changelog — APAPUMP

## [1.5.1] — 2026-12-28

### Fixed

- **`setExtraOutput()` wrote the relay chip on every call**, even when the output did not change — a sketch that set
  an extension relay every `loop()` or every second caused needless I2C traffic. It now writes only when the state
  really changes. No API change, no RAM change.
- **`'EEPROM' defined but not used` warning** in every sketch: `<EEPROM.h>` is now included only by the library
  `.cpp`. A sketch that uses EEPROM itself includes `<EEPROM.h>` (as before).

## [1.5.0] — 2026-12-12

### Added

- **Settable freeze cycle** — `enableFreezeProtection(tempCb, thresholdC, onMin, offMin)`: run and rest time in
  minutes (1–255, 0 counts as 1). Defaults 5 / 10, so existing two-argument calls behave exactly as before.
- **`setFreezeCycle(onMin, offMin)`** — change the cycle at any time, also while protection runs; acts at once (e.g. a
  shorter rest in hard frost). Not saved: set it in `setup()`.
- Constants `APAPUMP_FREEZE_ON_MIN` (5) and `APAPUMP_FREEZE_OFF_MIN` (10).

### Changed

- `APAPUMP_FREEZE_ON_SEC` / `APAPUMP_FREEZE_OFF_SEC` stay, derived from the new constants; they now only mean the
  default, not the live cycle.

### Fixed

- Docs: the freeze durations were described as overridable via `build_flags` — they never were (`constexpr`). Use
  `enableFreezeProtection()` / `setFreezeCycle()` instead.

RAM +2 B. No EEPROM change.

## [1.4.0] — 2026-12-10

### Added

- **Smart UVC lamp control** — `enableUVCControl(startDelayS, minOnMin, minOffMin)`: the lamp runs only
  while the pump runs in `AUTO` (never in still water, off in manual modes and during a pump alarm), after a
  start delay, with minimum ON / OFF times (fewer starts, longer lamp life).
  `setUVCPermitCallback()` with `UVC_ALLOW` / `UVC_DENY` (after the minimum ON time) / `UVC_DENY_NOW` lets
  the sketch decide when UV is useful (schedule, shock, water temperature).
- **UVC ON/OFF, saved** — `setUVCEnabled()` / `isUVCEnabled()`, `isUVCOn()`. OFF keeps the lamp dark
  (servicing). Settings byte bit 5, stored inverted: a 1.3.x block reads ON — no reset, no silent change.
- **Lamp hours and starts** — `getUVCLampHours()`, `getUVCStarts()`, `resetUVCLamp()`; own 10-byte EEPROM
  block at `APAPUMP_UVC_EEPROM_ADDR` (535–544) with its own magic, so the saved settings are untouched.
- **Lamp failure detection** — with pump and lamp on one current sensor, the current step at each lamp
  switch-on (averaged before / after windows) is learned and checked: `getUVCHealth()`
  (`UVC_HEALTH_UNKNOWN` / `_OK` / `_NO_CURRENT`), `getUVCLampCurrent()`. Lamps below ~20 W stay UNKNOWN.
- Constants (`#ifndef`): `APAPUMP_UVC_MEASURE_SEC`, `APAPUMP_UVC_AVG_SEC`, `APAPUMP_UVC_AVG_MIN_N`,
  `APAPUMP_UVC_LEARN_STARTS`, `APAPUMP_UVC_MIN_STEP_A`, `APAPUMP_UVC_FAIL_PCT`, `APAPUMP_UVC_EEPROM_ADDR`.
- New example `06_uvc_control`.

### Changed

- **Heater modes: the heat pump stays off while freeze protection is active** — its 5 min on / 10 min rest
  cycles would short-cycle the compressor; beats the minimum ON time like a pump alarm. `AUX_FOLLOWER` is
  unchanged.
- With a UVC lamp on the current sensor (smart control): the overcurrent check and current learning pause
  30 s after every lamp switch, and the learned lamp current is subtracted while the lamp is on.
- `enableUVC()` (follower) unchanged; its docs now point out that the 5 s / 30 s defaults run the lamp in
  still water.

### Fixed

- **ESP32 / ESP8266: settings are now saved.** The library never called `EEPROM.begin()`, so nothing survived
  a reboot unless the sketch opened the EEPROM itself. `pump.begin()` now opens 600 bytes (the whole APA
  address map) unless it is already open large enough. AVR and STM32 are not affected. Build-tested only.
- Example 04: `snprintf` row could be flagged as truncated on ESP8266 (`-Wformat-truncation`) — values bounded.

### Footprint

- RAM +31 B in every sketch (5th flag byte, lamp members). Flash: the lamp code is reached only through a
  hook set by `enableUVC()` / `enableUVCControl()`, so a sketch without a lamp does not link it — about
  +0.5 KB without a lamp, +1.1 KB with the follower, +3.6 KB with smart control (AVR, examples 01 / 04 / 06).

## [1.3.3] — 2026-11-11

### Fixed

- **Max pool now ends a running solar heating run.** Before, Max pool only blocked a heating run from
  starting: a run already going continued until the collector was less than `stopDelta` warmer than the
  pool, so on a sunny afternoon the pool could end above Max pool. Now the run ends once the pool reaches
  Max pool, and heating may start again below Max pool − `APAPUMP_SOLAR_MAX_POOL_HYST_C` (new, 0.5 °C,
  `#ifndef`) so it does not toggle at the limit. Cooling above Max pool is unchanged. Found by the
  APA-CONTROLLER manual review.

### Footprint

- +0 B RAM, +54 B flash (example 05). Built on AVR only (Mega, Uno; patch to the solar heating rule).

## [1.3.2] — 2026-11-11

### Fixed

- **Running overheat protection switches the heater off at once** (heater modes). Before, a heat pump that
  was already on kept running for the rest of its 10-minute minimum ON time while the collector was above
  `safetyTemp` and overheat protection pushed hot water into the pool. Now overheat protection beats the
  minimum ON time, like a pump alarm; the 10-minute minimum OFF time follows. Only while the protection
  really runs (`AUTO`, no pump alarm) — in `FORCE_OFF` / `FORCE_ON` the valve is closed and the heater keeps
  its normal rules. When normal solar heating takes over, the heater still finishes its minimum ON time
  (both heat the pool; the guard protects the compressor). Found on the APA-CONTROLLER bench.

### Footprint

- +0 B RAM, +10 B flash (example 05). Built on AVR only (Mega, Uno; patch to the heater rule).

## [1.3.1] — 2026-11-10

### Fixed

- **`FORCE_OFF` and a latched pump alarm no longer wait for the AUX after-run** (`enableAux()`'s
  `stopLeadS`). Before, with AUX on, the stop switched AUX off and kept the pump running for the lead —
  e.g. 120 s with a heat pump. Manual OFF should stop at once (someone may be working at the pump), and a
  sketch that stops the pump on a dry-run / high-pressure / overload alarm (as the README recommends) left it
  running dry or overloaded for the whole lead. Now AUX and the pump go off together; an after-run already
  counting is cut short. Normal stops (schedule end, solar run end) keep the after-run. UVC still gets its
  post-delay. Found on the APA-CONTROLLER bench.

### Footprint

- Mega: +0 B RAM, +32 B flash (example 05 and APA-CONTROLLER). Built on the Mega only (patch to the stop sequence).

## [1.3.0] — 2026-11-09

### Behaviour changes (read before updating)

1. **Solar overheat protection no longer overrides `FORCE_OFF`.** It runs only in `AUTO` and never while a
   pump alarm is latched (manual OFF usually means someone works at the pump; after a dry run there is no
   water to circulate). `isSolarSafetyActive()` still reports a hot collector in every mode.
2. **Solar no longer replaces the schedule.** Default `SOLAR_WITH_SCHEDULE`: the schedule keeps driving the
   pump, solar heating and cooling are extra runs. `setSolarDrive(SOLAR_WITH_CATCHUP)` restores 1.2.0.
3. **The solar valve follows the solar demand during a run** (before: set only at pump start, so it stayed
   open while the collector cooled, or closed while it warmed). After every valve change the pressure
   checks and baseline learning pause for 30 s (`APAPUMP_VALVE_SETTLE_SEC`).
4. **Invalid temperatures stop solar logic** instead of being used: outside −20…100 °C, exactly 85.0
   (DS18B20 power-on) or exactly −1.0 (old "not ready"). A pool temperature callback is now required for
   solar (before, a missing one counted as 0 °C → heating all day).
5. **Saved settings:** solar mode, Max pool, AUX mode, heater target and `setPressureEnabled()` are saved.
   `enableSolar()`'s `useValve` / `maxPoolTemp` and `enableAux()` are first-boot defaults only.
6. **EEPROM layout version 2 (15 bytes, 520–534).** Upgrading resets the block once: the clean-filter
   pressure, daily target and counters are learned / set again.
7. In heater modes the pump stops without the AUX stop lead when AUX was already off. `AUX_FOLLOWER`
   (the default of `enableAux()`) behaves exactly as before.
8. While a pump alarm is latched, solar asks for no extra runs (heating, cooling, overheat) — the schedule
   still runs as before; your sketch decides whether to stop the pump on an alarm.

### Added

- Heater (heat pump) on the AUX relay: `AuxMode` (`AUX_DISABLED`, `AUX_FOLLOWER`, `HEATER_SIMPLE`,
  `HEATER_FULL`), `setAuxMode()`, `setHeaterTarget()` (15–40 °C, default 28), `setHeaterPermitCallback()`
  (e.g. cheap tariff), `isHeaterOn()`. Solar first; off on a pump alarm; no extra pump runs; minimum
  ON/OFF 10 min (`APAPUMP_HEATER_MIN_ON_SEC` / `_MIN_OFF_SEC`); `HEATER_FULL` hysteresis `APAPUMP_HEATER_HYST_C`.
- Solar: `SolarMode` (`SOLAR_OFF`, `SOLAR_PUMP`, `SOLAR_VALVE`), `setSolarMode()`, `setSolarMaxPool()`
  (0 = no limit), `SolarDrive` + `setSolarDrive()`, `isSolarRunning()`, `isSolarValveOpen()`,
  `isSolarSensorOk()` (status "Solar sensor fault" / "Solar sensor OK").
- `setPoolTempCallback()` — one pool temperature for solar and `HEATER_FULL`.
- `hasSavedSettings()` — apply your own first-boot defaults without overwriting saved choices.
- Constants (`#ifndef`): `APAPUMP_TEMP_MIN_C`, `APAPUMP_TEMP_MAX_C`, `APAPUMP_FREEZE_HYST_C`,
  `APAPUMP_VALVE_SETTLE_SEC`, `APAPUMP_HEATER_*`.
- Example `05_solar_heater`. README: solar rewrite, "Day/night gate — why it exists", heater section with
  the relay rule, "Saved settings".

### Fixed

Found on the bench before release (APA board, DS18B20 in hot water / ice, fake pressure):
- Solar extra runs went on during a latched pump alarm (a dry pump kept running for solar heating).
- After an alarm was acknowledged while solar was heating, the heater switched on for its whole minimum
  ON time: it is checked before solar re-evaluates, and the alarm had cleared solar's state. "Solar first"
  now also holds while solar **can** heat (valid collector above pool + startDelta, inside the day gate).
- A saved `AuxMode` switched the AUX relay on in a sketch that never called `enableAux()` this boot. A
  saved mode now never activates a relay the sketch did not register.

Found in review:

- **Freeze protection was off exactly below 0 °C** — readings below 0 were treated as "not ready". They are
  valid now; an invalid reading no longer ends an active protection, which ends only at threshold +
  `APAPUMP_FREEZE_HYST_C` (1.0 °C; before, no hysteresis).
- Missing collector sensor (−127) made solar cooling run nonstop while the pool was above `maxPoolTemp`;
  the DS18B20 power-on value 85.0 started a false overheat run. Both are invalid readings now.
- Example 02: `rtc.getEpoch()` does not exist in the DS3231 library (→ `RTClib::now().unixtime()`); the
  time of day was never updated, so the schedule never switched the pump; the hand-written schedule check
  missed slots across midnight (→ `gui.isTimerActive()`); the in-sketch `#define APA_LCD_USE_DS3231` caused
  a link error and is removed. The same `getEpoch()` call was fixed in README, API.md and example 03.
- Docs: `begin()` writes all relays OFF as `0xFF` on the active-low default board (README said `0x00`);
  overriding `APAPUMP_EEPROM_ADDR` needs `build_flags` (a sketch `#define` does not reach the library .cpp).

### Footprint

- +13–16 B RAM, about +1.5 KB flash (example 01; all five examples on all five platforms, zero library warnings).

## [1.2.0] — 2026-10-01

### Added

- `setPressureEnabled(bool)` / `isPressureEnabled()` — switch pressure monitoring off and on at runtime (after `enablePressure()`), e.g. from an installer menu for pools without a pressure sensor. OFF stops the dry-run, high-pressure and filter-status checks and clears the last reading and both learned baselines (a stale reading would otherwise stay in the checks); the stored clean-filter pressure is kept. Before 1.2.0 pressure monitoring could only be enabled, never disabled. 0 bytes RAM.
- README section "Pressure sensor optional".

## [1.1.1] — 2026-10-01

### Fixed

- **The sample that raised an alarm was still learned.** 1.1.0 stopped learning while an alarm is active, but in `update()` the 10 s learning tick ran *before* the safety checks, so the one pressure sample that triggered the alarm was added to the baseline first; `_updateCurrentEma()` likewise added the overcurrent sample before comparing it. During the 5-sample start-up average one such sample weighs 20–100 % — found on the APA-CONTROLLER bench, where a 3.1 bar overpressure sample raised the baseline from 0.20 to 0.93 bar (and as the 5th sample it would have become the clean-filter pressure). Now the safety checks run first, the learning tick is skipped once an alarm is raised, and the current is compared before it is learned.

## [1.1.0] — 2026-09-30

### Added

- **Filter status is now real.** `getFilterStatus()` returns `FILTER_CLEAN` / `FILTER_FILLING` / `FILTER_BACKWASH_NEEDED` from the rise of the running pressure (solar valve closed) above the clean-filter pressure — previously it always returned `FILTER_UNKNOWN`. Status only, no alarm.
- **Clean pressure learned automatically** on the first run after installation (first stable baseline, ~80 s of running, pump running with solar valve closed, at least 0.1 bar) and saved to EEPROM.
- New overridable constants (`build_flags`): `APAPUMP_FILTER_WARN_DELTA` (0.4 bar), `APAPUMP_FILTER_BACKWASH_DELTA` (0.8 bar), `APAPUMP_CURRENT_MIN_A` (0.5 A).
- README: new sections "Filter status — when to backwash", "Overcurrent protection" (incl. direct drive vs. external contactor) and "Stopping the pump on an alarm".

### Changed

- `learnCleanPressure()` no longer copies one raw reading (a spike, or a stopped pump, could be stored). It clears the stored value and restarts the valve-closed baseline; the next ~80 s of running learns the new clean pressure. With the pump off, it waits for the next run.
- Default filter thresholds 0.3 / 0.6 bar → 0.4 / 0.8 bar (household pools).
- Current readings below `APAPUMP_CURRENT_MIN_A` (0.5 A) are ignored: no motor on the sensor (noise, or only an external contactor's coil). Overcurrent protection stays silent instead of learning noise and raising false alarms.
- `setCleanPressure()` clamps negative values to 0 (= not learned).

### Fixed

- **Safety: learned baselines kept learning during an alarm.** The library does not stop the pump on an alarm, so a dry-running pump taught the pressure baseline ~0 bar within ~50 s — after `acknowledgeAlarm()` the dry-run check (`pressure < baseline × 40 %`) could never fire again until reboot. An overcurrent likewise raised its own threshold. Now neither baseline is updated while an alarm is active, and pressure below `APAPUMP_PRESSURE_ABS_MIN` (0.1 bar) is never learned.
- **Baselines no longer rest on one reading.** The start-up EMA was seeded with the first sample and kept ~81 % of it after 5 samples (weight 5 %), so one spike at 30 s could set the dry-run, overcurrent and clean-filter reference. The first 5 samples are now averaged, then the slow EMA takes over.
- Docs: the relative high-pressure alarm (`setPressurePeakAlarm()`) was described as dirty-filter detection. Its baseline follows slow changes within minutes, so it only catches **sudden** rises — filter clogging is reported by `getFilterStatus()`.
- Docs: overcurrent is checked with each 10 s current sample, not "every update() tick".
- Docs: `getPressureBaseline()` needs 5 samples (~80 s of running), not "5 pump runs".
- Docs + example 03: post-shock bridge uses an elapsed-time check (the old `millis() < until` form breaks when `millis()` wraps); `maxPressure` example 4.0 → 2.5 bar (household filter rating).
- EEPROM address map updated: APADOSE 192–291 (25 B × 4), APASENSE 582–587.

## [1.0.3] — 2026-06-11

### Fixed

- Updated "Wiring a buzzer or alarm output" section to show both a direct GPIO pattern and the recommended APASENSE integration (`alert(BUZZER_ALARM, true)` / `stopAlert()`).
- Fixed commented `setLed` example: index corrected from 4 to 0 (APASENSE LED index is 0–3, mapping to PCF P4–P7).

## [1.0.2] — 2026-06-10

### Fixed

- Fixed state machine diagram alignment in README (consistent right-border column throughout).
- Fixed freeze protection feature bullet: "continuous run" → "cyclic run (5 min ON / 10 min rest)" to match v1.0.1 behaviour.
- Fixed SRAM footprint callout: now references Arduino Uno (2 KB) instead of Mega to better reflect the lightweight design goal.
- Added "Wiring a buzzer or alarm output" section to README showing the alarm callback pattern for physical indicators.

## [1.0.1] — 2026-06-09

### Fixed

- **Freeze protection now cycles instead of running continuously.** When pool temp drops below threshold, the pump runs for `APAPUMP_FREEZE_ON_SEC` (5 min default) then rests for `APAPUMP_FREEZE_OFF_SEC` (10 min default), repeating until temp rises. Brief periodic circulation is sufficient to prevent pipe freeze and saves significant energy compared to continuous operation. Override defaults via `build_flags`: `-DAPAPUMP_FREEZE_ON_SEC=180`.
- Cycle timing reuses existing `_pumpStartMs` / `_pumpStopMs` timestamps — zero extra SRAM.
- Fixed `setActiveLow()` example in README: the call was shown commented-out, implying it was optional rather than required.
- Fixed state machine diagram: alarm list annotation was merged onto the `_shouldPumpRun() = false` line, making both unreadable.
- Fixed README logo path (`apapump.png` → `apapump-logo.png`).

## [1.0.0] — 2026-06-05

### Added

**Core state machine**
- Non-blocking priority engine: IDLE → STARTING → RUNNING → STOPPING
- PCF8574AT I2C relay expander mode (default, 0x3C) and direct Arduino GPIO mode
- Zero-arg constructor targets APA Devices HMI board v1.0 (pump=P0, uvc=P1, aux=P2, valve=P3)
- Safe boot: all relays written OFF at `begin()`
- `setActiveLow()` for active-low relay modules (GPIO mode)
- Extension relay management: `setExtraOutput()` / `getExtraOutput()` for PCF bits 4–7
- Min OFF time (60 s) between pump cycles; min run time (300 s, configurable)
- STARTING cancellation: sequence aborts cleanly if request disappears during UVC pre-delay

**Manual override**
- `setManualMode(FORCE_ON / FORCE_OFF / AUTO)` with full guard suspension
- Auto-return timeout via `setManualTimeout(minutes)` or constructor parameter
- Auto-return at midnight via `setManualAutoReset(true)` (requires RTC callback)
- 30-minute manual-mode status reminder via `setStatusCallback()`
- Solar valve closes immediately on `FORCE_ON` entry (full system pressure for vacuuming)

**Follower devices**
- UVC sanitizer: configurable pre-delay (5 s default) and post-delay (30 s default)
- AUX device: configurable start-delay (10 s) and stop-lead (30 s)

**Solar heating**
- Absorber–pool temperature dead-band hysteresis (`startDelta` / `stopDelta`)
- Pool cooling mode: runs when absorber < pool − coolDelta and pool > maxPoolTemp
- Solar safety (Priority 0): absorber > safetyTemp (50 °C) forces pump ON + valve OPEN; overrides `FORCE_OFF`; auto-clears with status message
- Day/night boundary gate via `setSolarDayNight(epochCb, startHour, endHour)`
- Solar valve mode: sustained (default) or pulse

**Scheduling and daily tracking**
- `scheduleCb` drives pump on/off in non-solar mode
- `externalRequestCb` for priority-3 on requests (post-shock bridge pattern)
- `dailyTargetCb` for live target from APALCDGUI timer sum
- Daily runtime accumulation with minute-resolution counter
- Midnight rollover via RTC epoch (any day change detected) or millis() 24-hour fallback
- `setDailyTarget()` / `getDailyRuntimeMinutes()` / `isDailyTargetMet()` / `resetDailyCounter()`

**Safety: overcurrent**
- EMA-learned current baseline (alpha = 0.05, 10-second sample interval)
- 5-sample cold-start gate before alarm arms; 1.5× threshold fires `PUMP_ALARM_OVERCURRENT` (latching)
- 30-second inrush settle before EMA sampling begins
- `resetCurrentBaseline()` for post-service recalibration

**Safety: pressure**
- Dual pressure EMA baselines: normal running and solar-valve-open (valve adds head resistance)
- Dry-run detection: pressure < 40% of EMA baseline → `PUMP_ALARM_LOW_PRESSURE`
- Pre-EMA absolute guard: pressure < 0.1 bar fires dry-run alarm before EMA builds
- Absolute overpressure: pressure > `maxPressure` → `PUMP_ALARM_HIGH_PRESSURE`
- EMA-relative overpressure: pressure > baseline × (1 + peakPct%) → `PUMP_ALARM_HIGH_PRESSURE`
- `getPressureBaseline()` returns learned normal-running pressure for HMI display
- Filter status stubs (`learnCleanPressure`, `getFilterStatus`…) — deferred to post-field-testing

**Safety: freeze protection**
- `enableFreezeProtection(tempCb, thresholdC = 4.5f)` at Priority 4
- Dry-run interlock: suppressed if pressure EMA confirms no water in pipes
- `isFreezeActive()` for HMI status display

**Safety: flow switch stub**
- `setFlowCallback(cb)` — fires `PUMP_ALARM_NO_FLOW` if no flow after 30 s settle

**Catch-up window**
- `setCatchupWindow(startHour, endHour)` restricts daily catch-up to configured hours
- Window wraps midnight if startHour > endHour; silently ignored without RTC

**Callbacks and state query**
- `setPumpStateCallback(cb)`, `setPumpAlarmCallback(cb)`, `setStatusCallback(cb)`
- `getAlarm()` — poll current alarm type at any time
- `getState()`, `isRunning()`, `isFreezeActive()`, `getPressureBaseline()`

**EEPROM**
- 12-byte config block at address 520 (configurable via `APAPUMP_EEPROM_ADDR`)
- Magic number + version + checksum; mismatch resets to factory defaults
- ESP32 / ESP8266: `EEPROM.commit()` called automatically on every save
