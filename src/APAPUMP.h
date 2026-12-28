// APAPUMP — Pool filtration pump controller for APA Devices pool automation
//
// Controls the main filtration pump and optional outputs (UVC lamp with smart control,
// AUX device / heat pump, solar valve) via a PCF8574AT I2C relay expander or direct
// Arduino output pins.
// Designed to integrate with APADOSE (dosing) and APALCDGUI (HMI display).
//
// Minimal usage (APA HMI board v1.0 with PCF8574AT):
//   ApaPump pump;                         // 1. global — PCF at 0x3C, APA defaults
//   void setup() {                        // 2. setup
//       Wire.begin();                     //    required for PCF mode
//       pump.begin();                     //    init relays, all OFF
//   }
//   void loop() { pump.update(); }        // 3. loop — non-blocking state machine
//
// Direct GPIO mode:
//   ApaPump pump(RELAY_DIRECT, 7);        // pump relay on pin 7
//   void setup() { pump.begin(); }
//
// Manual override:
//   pump.setManualMode(FORCE_ON);         // force pump on (e.g. vacuuming)
//   pump.setManualMode(AUTO);             // return to automatic control

#pragma once

#include <Arduino.h>
#include <Wire.h>

// ---- Version ----------------------------------------------------------------
#define APAPUMP_VERSION "1.5.1"

// ---- EEPROM base address (15 bytes: 520–534) --------------------------------
// APA library address map — do not overlap these ranges:
//
//   0 –127   free  (128 bytes)
//   128–177  APAPHX2_ADS1115        50 bytes
//   178–188  free  (11 bytes)
//   189–191  APADOSE global          3 bytes  [pool volume, dead-band]
//   192–291  APADOSE per-pump      100 bytes  [25 B × up to 4 instances]
//   292–499  free  (208 bytes)
//   500–501  APALCDGUI brightness    2 bytes
//   502–508  APALCDGUI timers        7 bytes  [default 3 slots; up to 13 B with MAX_TIMERS=6 → ends 514]
//   509–519  free  (11 bytes min, 5 bytes min when MAX_TIMERS=6)
//   520–534  APAPUMP                15 bytes  ← this library: settings (12 bytes before 1.3.0)
//   535–544  APAPUMP                10 bytes  ← UVC lamp block (1.4.0, APAPUMP_UVC_EEPROM_ADDR)
//   545–581  free  (APAPUMP expansion reserve)
//   582–587  APASENSE                6 bytes
//   588–    free
//
// Override with build_flags (a #define in the sketch does not reach the library's .cpp):
//   build_flags = -DAPAPUMP_EEPROM_ADDR=550     (the UVC block follows at +15)
#ifndef APAPUMP_EEPROM_ADDR
#define APAPUMP_EEPROM_ADDR 520
#endif

// ---- Constants --------------------------------------------------------------
// APAPUMP_CURRENT_SAMPLE_MS: current and pressure baselines (EMA) are updated every
// 10 s while the pump is running and past the inrush settle window, and never while
// an alarm is active. The overcurrent check runs on the same 10 s tick, so a fault
// is detected within 10 s. Documented so advanced users can reason about response
// time vs. baseline stability.
constexpr uint16_t APAPUMP_MIN_OFF_SEC        = 60;    // minimum pause after pump stops (non-manual)
constexpr uint16_t APAPUMP_MIN_RUN_SEC        = 300;   // default minimum run time before stopping
constexpr uint16_t APAPUMP_VALVE_PULSE_MS     = 500;   // default pulse width for VALVE_PULSE mode
constexpr uint32_t APAPUMP_CURRENT_SAMPLE_MS  = 10000; // EMA sample interval (current + pressure EMA)
constexpr uint16_t APAPUMP_CURRENT_SETTLE_SEC = 30;    // seconds after pump-on before EMA sampling starts

// Phase 2 — pressure safety and freeze protection
constexpr float    APAPUMP_FREEZE_THRESHOLD_C  = 4.5f; // freeze protection activates below this pool temp (°C)
constexpr uint8_t  APAPUMP_FREEZE_ON_MIN       = 5;    // freeze cycle default: pump run (min), see setFreezeCycle() (1.5.0)
constexpr uint8_t  APAPUMP_FREEZE_OFF_MIN      = 10;   // freeze cycle default: rest between runs (min) (1.5.0)
constexpr uint16_t APAPUMP_FREEZE_ON_SEC       = APAPUMP_FREEZE_ON_MIN  * 60;  // = the DEFAULT run, kept for old sketches
constexpr uint16_t APAPUMP_FREEZE_OFF_SEC      = APAPUMP_FREEZE_OFF_MIN * 60;  // = the DEFAULT rest, kept for old sketches
constexpr uint8_t  APAPUMP_PRESSURE_DRYRUN_PCT = 40;   // pressure must be >= this % of EMA baseline to confirm flow
constexpr float    APAPUMP_PRESSURE_ABS_MIN    = 0.1f; // min pressure (bar) of a running pump: dry-run limit
                                                       // before the EMA is built; lower readings are never learned

// Overridable via build_flags (e.g. -DAPAPUMP_CURRENT_MIN_A=0.3f) — see README.
// Current below this is not a motor (sensor noise, or only an external contactor's coil
// passes the sensor): it is never learned and never triggers PUMP_ALARM_OVERCURRENT.
#ifndef APAPUMP_CURRENT_MIN_A
#define APAPUMP_CURRENT_MIN_A          0.5f
#endif
// Filter status: rise of the running pressure above the clean-filter pressure (bar).
#ifndef APAPUMP_FILTER_WARN_DELTA
#define APAPUMP_FILTER_WARN_DELTA      0.4f   // FILTER_FILLING at clean + 0.4 bar
#endif
#ifndef APAPUMP_FILTER_BACKWASH_DELTA
#define APAPUMP_FILTER_BACKWASH_DELTA  0.8f   // FILTER_BACKWASH_NEEDED at clean + 0.8 bar
#endif
// Temperature readings outside this range, exactly 85.0 (DS18B20 power-on value) or exactly
// -1.0 (the "not ready" value of APAPUMP <= 1.2.0) are invalid and never used for control.
#ifndef APAPUMP_TEMP_MIN_C
#define APAPUMP_TEMP_MIN_C            -20.0f
#endif
#ifndef APAPUMP_TEMP_MAX_C
#define APAPUMP_TEMP_MAX_C            100.0f
#endif
#ifndef APAPUMP_FREEZE_HYST_C
#define APAPUMP_FREEZE_HYST_C          1.0f   // freeze protection ends at threshold + 1.0 °C
#endif
#ifndef APAPUMP_SOLAR_MAX_POOL_HYST_C
#define APAPUMP_SOLAR_MAX_POOL_HYST_C  0.5f   // heating stops at Max pool, may start again below Max pool - 0.5 °C
#endif
#ifndef APAPUMP_VALVE_SETTLE_SEC
#define APAPUMP_VALVE_SETTLE_SEC       APAPUMP_CURRENT_SETTLE_SEC  // no pressure checks/learning after a valve change
#endif
// Heater (AUX in HEATER_SIMPLE / HEATER_FULL)
#ifndef APAPUMP_HEATER_HYST_C
#define APAPUMP_HEATER_HYST_C          1.0f   // FULL: on below target - 1.0 °C, off at target
#endif
#ifndef APAPUMP_HEATER_MIN_ON_SEC
#define APAPUMP_HEATER_MIN_ON_SEC      600    // heat-pump short-cycling guard
#endif
#ifndef APAPUMP_HEATER_MIN_OFF_SEC
#define APAPUMP_HEATER_MIN_OFF_SEC     600
#endif
#ifndef APAPUMP_HEATER_TARGET_DEFAULT
#define APAPUMP_HEATER_TARGET_DEFAULT  28     // °C, first-boot heater target
#endif
constexpr uint8_t  APAPUMP_HEATER_TARGET_MIN  = 15;    // setHeaterTarget() range (°C)
constexpr uint8_t  APAPUMP_HEATER_TARGET_MAX  = 40;
// UVC lamp control (enableUVCControl(), 1.4.0)
#ifndef APAPUMP_UVC_MEASURE_SEC
#define APAPUMP_UVC_MEASURE_SEC        10     // lamp current step measured this long after switch-on (strike + warm-up)
#endif
#ifndef APAPUMP_UVC_AVG_SEC
#define APAPUMP_UVC_AVG_SEC            2      // before / after current windows are averaged over this time
#endif
#ifndef APAPUMP_UVC_AVG_MIN_N
#define APAPUMP_UVC_AVG_MIN_N          5      // fewer readings in a window -> measurement skipped
#endif
#ifndef APAPUMP_UVC_LEARN_STARTS
#define APAPUMP_UVC_LEARN_STARTS       3      // valid steps averaged into the learned lamp current (max 3)
#endif
#ifndef APAPUMP_UVC_MIN_STEP_A
#define APAPUMP_UVC_MIN_STEP_A         0.08f  // smaller learned step (lamp below ~20 W) -> health stays UNKNOWN
#endif
#ifndef APAPUMP_UVC_FAIL_PCT
#define APAPUMP_UVC_FAIL_PCT           50     // step below this % of the learned one -> UVC_HEALTH_NO_CURRENT
#endif
#ifndef APAPUMP_UVC_EEPROM_ADDR
#define APAPUMP_UVC_EEPROM_ADDR        (APAPUMP_EEPROM_ADDR + 15)  // own 10-byte lamp block, right after the settings
#endif

// ---- Enums ------------------------------------------------------------------

/** Relay driver mode — selects PCF8574AT I2C expander or direct Arduino GPIO. */
enum RelayDriver  : uint8_t { RELAY_DIRECT, RELAY_PCF };

/** Manual override mode.
 *  AUTO:      priority engine decides (schedule, solar, catch-up).
 *  FORCE_ON:  pump forced on, guards suspended, solar valve closed.
 *  FORCE_OFF: pump forced off, guards suspended; solar safety override still applies. */
enum ManualMode   : uint8_t { AUTO, FORCE_ON, FORCE_OFF };

/** Pump state machine state. */
enum PumpState    : uint8_t { IDLE, STARTING, RUNNING, STOPPING };

/** Solar valve operating mode. */
enum ValveMode    : uint8_t { VALVE_SUSTAINED, VALVE_PULSE };

/** Solar mode (saved). SOLAR_PUMP: no valve — solar only switches the filtration pump
 *  (collector always in the loop). SOLAR_VALVE: 3-way valve on the valve relay (P3). */
enum SolarMode    : uint8_t { SOLAR_OFF, SOLAR_PUMP, SOLAR_VALVE };

/** How solar and the schedule share the pump (not saved — set in setup()).
 *  SOLAR_WITH_SCHEDULE (default): the schedule drives the pump; solar heating/cooling are extra runs.
 *  SOLAR_WITH_CATCHUP: solar is the only driver, the schedule gives the daily target (1.2.0 behaviour). */
enum SolarDrive   : uint8_t { SOLAR_WITH_SCHEDULE, SOLAR_WITH_CATCHUP };

/** AUX relay mode (saved). AUX_FOLLOWER: on/off with the pump (1.2.0 behaviour — ozone etc.).
 *  HEATER_SIMPLE: follower + solar first + heater rules; the heat pump regulates itself.
 *  HEATER_FULL: HEATER_SIMPLE + thermostat on the pool temperature (setHeaterTarget()). */
enum AuxMode      : uint8_t { AUX_DISABLED, AUX_FOLLOWER, HEATER_SIMPLE, HEATER_FULL };

/** Answer of the UVC permit callback (enableUVCControl(), 1.4.0).
 *  UVC_ALLOW:    the lamp may run (it still waits for the start delay and the minimum OFF time).
 *  UVC_DENY:     the lamp stops once its minimum ON time is over (e.g. a schedule slot ended).
 *  UVC_DENY_NOW: the lamp goes off at once (e.g. a shock started). */
enum UvcPermit    : uint8_t { UVC_ALLOW, UVC_DENY, UVC_DENY_NOW };

/** UVC lamp health from the current step at each lamp switch-on (pump and lamp on one current sensor).
 *  UNKNOWN:    not learned yet, no current sensor, or a lamp too small for the sensor (< APAPUMP_UVC_MIN_STEP_A).
 *  OK:         the last step matched the learned lamp current.
 *  NO_CURRENT: the last step was below APAPUMP_UVC_FAIL_PCT % of the learned one (lamp, ballast, fuse, cable). */
enum UvcHealth    : uint8_t { UVC_HEALTH_UNKNOWN, UVC_HEALTH_OK, UVC_HEALTH_NO_CURRENT };

/** Filter status: rise of the running pressure above the clean-filter pressure.
 *  UNKNOWN until a clean pressure and a pressure baseline exist (see getFilterStatus()). */
enum FilterStatus : uint8_t { FILTER_UNKNOWN, FILTER_CLEAN, FILTER_FILLING, FILTER_BACKWASH_NEEDED };

/** Pump alarm types — all are latching (require acknowledgeAlarm()).
 *  The library never stops the pump on an alarm — the alarm callback decides the action.
 *  OVERCURRENT: current > 1.5× learned baseline (direct-drive pumps only, see setCurrentCallback()).
 *  LOW_PRESSURE: dry-run — pressure too low for a running pump.
 *  HIGH_PRESSURE: above the absolute maxPressure, or (if enabled) a SUDDEN rise above the
 *                 learned baseline. A slowly clogging filter is reported by getFilterStatus().
 *  NO_FLOW: flow switch reports no flow after settle (hardware stub). */
enum PumpAlarm    : uint8_t {
    PUMP_ALARM_NONE,
    PUMP_ALARM_OVERCURRENT,
    PUMP_ALARM_LOW_PRESSURE,
    PUMP_ALARM_HIGH_PRESSURE,
    PUMP_ALARM_NO_FLOW
};

// ---- Main class -------------------------------------------------------------

class ApaPump {
public:

    // ---- Constructors -------------------------------------------------------

    /** Zero-arg: PCF8574AT at 0x3C, pump=P0, uvc=P1, aux=P2, valve=P3.
     *  Targets APA Devices HMI board v1.0 — no arguments needed. */
    ApaPump();

    /** Configurable constructor.
     *  RELAY_DIRECT — a: pump pin; b/c/d: uvc/aux/valve pins (0xFF = not wired); e: unused.
     *  RELAY_PCF    — a: 7-bit I2C address; b: pump bit; c/d/e: uvc/aux/valve bits (0xFF = unused).
     *  manualTimeoutMin: auto-return to AUTO after N minutes in manual mode (0 = never). */
    ApaPump(RelayDriver mode, uint8_t a,
            uint8_t  b = 0xFF, uint8_t c = 0xFF,
            uint8_t  d = 0xFF, uint8_t e = 0xFF,
            uint16_t manualTimeoutMin = 0);

    // ---- Core init ----------------------------------------------------------

    /** Initialise relay outputs — all relays OFF.
     *  PCF mode: writes 0x00 to PCF immediately. Call Wire.begin() before begin().
     *  scheduleCb:    returns true when a scheduler timer slot is active.
     *                 Used as on/off driver when solar is disabled.
     *  externalRequestCb: returns true when an external source requests the pump on.
     *  dailyTargetCb: returns total scheduled minutes per day.
     *                 Bridge: pump.begin(..., []() { return gui.getTimerTotalMinutes(); }) */
    void begin(bool     (*scheduleCb)()        = nullptr,
               bool     (*externalRequestCb)() = nullptr,
               uint16_t (*dailyTargetCb)()     = nullptr);

    /** Run all pump logic. Must be called every loop() — never blocks, never calls delay(). */
    void update();

    // ---- Relay driver -------------------------------------------------------

    /** Configure relay modules energised by LOW signal. Call before begin().
     *  PCF mode: inverts all bit writes (PCF LOW = relay ON, HIGH = relay OFF).
     *  DIRECT mode: drives GPIO LOW to energise the relay.
     *  The zero-arg constructor (APA HMI board v1.0) sets this automatically —
     *  the 74HC240 inverting buffer makes the board active-low. */
    void setActiveLow();

    // ---- Extension board outputs (PCF P4–P7) --------------------------------

    /** Control an extension relay on PCF bits 4–7 (optional lights/equipment board).
     *  Bit state is tracked inside _pcfState — preserved on every APAPUMP relay write.
     *  Writes the PCF only when the state really changes (1.5.1) — safe to call every loop().
     *  No-op if pcfBit is outside 4–7 range or in DIRECT mode. */
    void setExtraOutput(uint8_t pcfBit, bool on);

    /** Returns the current commanded state of an extension relay (PCF bits 4–7). */
    bool getExtraOutput(uint8_t pcfBit) const;

    // ---- Manual mode --------------------------------------------------------

    /** Set manual override mode.
     *  FORCE_ON/FORCE_OFF suspend all guards and the priority engine. Solar overheat
     *  protection runs only in AUTO (since 1.3.0; before it also overrode FORCE_OFF). */
    void       setManualMode(ManualMode m);
    ManualMode getManualMode() const;

    /** Auto-return to AUTO after N minutes in manual mode. 0 = never. Also set in constructor. */
    void setManualTimeout(uint16_t minutes);

    /** Auto-return to AUTO at midnight when setMidnightCallback() is registered. */
    void setManualAutoReset(bool enabled);

    // ---- State query --------------------------------------------------------

    /** Returns true when the pump relay is currently energised. */
    bool      isRunning() const;

    /** Returns the current pump state machine state. */
    PumpState getState() const;

    /** Returns true when freeze protection is currently forcing the pump on. */
    bool isFreezeActive() const;

    /** Returns the learned normal-running pressure baseline (bar, solar valve closed).
     *  0.0 until 5 samples are taken (~80 s of running after each boot). Use for HMI display. */
    float getPressureBaseline() const;

    // ---- Callbacks ----------------------------------------------------------

    /** Fires on every pump relay state change (true = ON, false = OFF). */
    void setPumpStateCallback(void (*cb)(bool running));

    /** Fires when a pump alarm condition is detected.
     *  All alarms except PUMP_ALARM_NONE are latching — call acknowledgeAlarm() to clear.
     *  Fires with PUMP_ALARM_NONE after acknowledgeAlarm() to confirm the clear. */
    void setPumpAlarmCallback(void (*cb)(PumpAlarm alarm));
    void acknowledgeAlarm();

    /** Returns the currently active alarm type (PUMP_ALARM_NONE when no alarm). */
    PumpAlarm getAlarm() const;

    /** Fires status and reminder messages:
     *  manual mode entry/exit, 30-min manual reminders, solar safety events. */
    void setStatusCallback(void (*cb)(const __FlashStringHelper* msg));

    // ---- Pump timing config -------------------------------------------------

    /** Minimum time the pump must run before it can stop (default APAPUMP_MIN_RUN_SEC = 300 s). */
    void setMinRunTime(uint16_t seconds);

    // ---- Optional followers -------------------------------------------------

    /** UVC sanitizer relay (PCF P1 or DIRECT pin b):
     *  ON preDelayS before pump starts, OFF postDelayS after pump stops. */
    void enableUVC(uint16_t preDelayS = 5, uint16_t postDelayS = 30);

    // ---- UVC lamp control (1.4.0) -------------------------------------------

    /** Smart UVC control instead of the enableUVC() follower (the last call wins): the lamp runs only
     *  while the pump is RUNNING in AUTO with no pump alarm, startDelayS after the pump start, at least
     *  minOnMin once on and at least minOffMin off before it starts again — never in still water.
     *  The permit callback decides when the lamp is wanted. */
    void enableUVCControl(uint16_t startDelayS = 60, uint8_t minOnMin = 30, uint8_t minOffMin = 10);

    /** When the lamp is wanted (UVC_ALLOW / UVC_DENY / UVC_DENY_NOW). nullptr = always UVC_ALLOW. */
    void setUVCPermitCallback(UvcPermit (*cb)());

    /** UVC ON/OFF (saved; also applies to the enableUVC() follower). OFF switches the lamp off at
     *  once and keeps it dark, e.g. while the UV unit is serviced. */
    void setUVCEnabled(bool on);
    bool isUVCEnabled() const;
    bool isUVCOn() const;                      // lamp relay on

    /** Lamp counters, saved in their own block at APAPUMP_UVC_EEPROM_ADDR. */
    uint16_t  getUVCLampHours() const;         // whole lamp hours
    uint16_t  getUVCStarts() const;            // lamp switch-ons
    float     getUVCLampCurrent() const;       // learned lamp current step in A, -1.0f = not learned
    UvcHealth getUVCHealth() const;            // from the current step (needs setCurrentCallback())
    void      resetUVCLamp();                  // after a lamp change: hours, starts, learned current -> 0

    /** AUX device relay (PCF P2 or DIRECT pin c — heat pump, ozone, etc.):
     *  ON startDelayS after pump starts, OFF stopLeadS before pump stops (= after-run).
     *  No after-run when the stop comes from FORCE_OFF or a latched pump alarm (since 1.3.1).
     *  First-boot mode AUX_FOLLOWER; see setAuxMode() for the heater modes. */
    void enableAux(uint16_t startDelayS = 10, uint16_t stopLeadS = 30);

    // ---- Optional solar heater ----------------------------------------------

    /** Register solar heating: sensors and constants (call every boot).
     *  Default drive SOLAR_WITH_SCHEDULE: the schedule keeps driving the pump and solar
     *  heating/cooling are extra runs (setSolarDrive(SOLAR_WITH_CATCHUP) = 1.2.0 behaviour).
     *  Dead band: pump starts when absorber > pool + startDelta,
     *             stops when absorber < pool + stopDelta (startDelta - stopDelta = hysteresis window).
     *  Overheat protection: absorber > safetyTemp starts the pump and opens the valve — only in
     *  AUTO and never on a latched pump alarm. Invalid temperatures stop all solar logic.
     *  useValve / maxPoolTemp are first-boot defaults; saved setSolarMode() / setSolarMaxPool()
     *  values win once they exist. */
    void enableSolar(
        float    (*solarTempCb)(),
        float    (*poolTempCb)()    = nullptr,
        bool     useValve           = false,
        float    startDelta         = 8.0f,
        float    stopDelta          = 3.0f,
        float    maxPoolTemp        = 0.0f,
        float    coolDelta          = 2.0f,
        float    safetyTemp         = 50.0f,
        ValveMode valveMode         = VALVE_SUSTAINED,
        uint16_t pulseDurationMs    = 500
    );

    /** Enable RTC-aware day/night boundary for solar logic (requires Unix epoch callback). */
    void setSolarDayNight(uint32_t (*epochCb)(),
                          uint8_t  dayStartHour   = 7,
                          uint8_t  nightStartHour = 20);

    /** Solar mode (saved). Call enableSolar() first — it registers the sensors and constants.
     *  SOLAR_OFF: no solar logic, no overheat protection, valve closed.
     *  SOLAR_VALVE without a valve relay is stored as SOLAR_PUMP. */
    void      setSolarMode(SolarMode m);
    SolarMode getSolarMode() const;

    /** Max pool temperature in whole °C (saved). 0 = no limit: no cooling AND no heating cap.
     *  enableSolar()'s maxPoolTemp is only the first-boot default. */
    void    setSolarMaxPool(uint8_t celsius);
    uint8_t getSolarMaxPool() const;

    /** Default SOLAR_WITH_SCHEDULE (see SolarDrive). Not saved. */
    void setSolarDrive(SolarDrive d);

    bool isSolarRunning() const;       // solar heating or cooling is commanding the pump
    bool isSolarSafetyActive() const;  // collector above safetyTemp (reported in every mode)
    bool isSolarValveOpen() const;     // valve relay commanded open
    bool isSolarSensorOk() const;      // false while solar is on and the collector or pool reading is invalid

    // ---- Pool temperature (shared) ------------------------------------------

    /** Pool temperature in °C for solar and HEATER_FULL. enableSolar()'s poolTempCb sets the same
     *  callback. Return -127.0f (or any invalid value) while the sensor is not ready. */
    void setPoolTempCallback(float (*cb)());

    // ---- Heater on the AUX relay --------------------------------------------

    /** AUX mode (saved). enableAux() sets the timing and gives first-boot default AUX_FOLLOWER. */
    void    setAuxMode(AuxMode m);
    AuxMode getAuxMode() const;

    /** HEATER_FULL target in whole °C, APAPUMP_HEATER_TARGET_MIN..MAX (saved). */
    void    setHeaterTarget(uint8_t celsius);
    uint8_t getHeaterTarget() const;

    /** Heater allowed only while cb returns true (e.g. a cheap-tariff input). nullptr = always. */
    void setHeaterPermitCallback(bool (*cb)());

    bool isHeaterOn() const;           // AUX relay on in a heater mode

    // ---- Saved settings -----------------------------------------------------

    /** true if valid saved settings were loaded by begin(). Lets a sketch apply its own
     *  first-boot defaults without overwriting the owner's choices on every boot. */
    bool hasSavedSettings() const;

    // ---- Optional current monitoring (overcurrent protection) ---------------

    /** Register a current reading callback in amps (APASENSE: adc.getCurrent()).
     *  Learns the pump's own normal current (EMA, alpha 0.05, one sample every 10 s while
     *  running); the alarm arms after 5 samples. No pump rating needs to be configured.
     *  Overcurrent: current > baseline × 1.5 → PUMP_ALARM_OVERCURRENT (latching), checked
     *  every 10 s. Readings below APAPUMP_CURRENT_MIN_A (0.5 A) are ignored — so with an
     *  external contactor (only its coil current passes the sensor) protection stays silent.
     *  No learning while an alarm is active. Baseline kept across pump cycles (RAM only). */
    void setCurrentCallback(float (*cb)());

    /** Reset the learned current baseline — call after pump service or replacement. */
    void resetCurrentBaseline();

    // ---- Optional pressure sensor -------------------------------------------

    /** Register a calibrated pressure callback (APASENSE: adc.getPressure()).
     *  maxPressure: absolute PUMP_ALARM_HIGH_PRESSURE limit (bar) — use the filter's rated
     *  maximum working pressure (household sand filters: often 2.5 bar). 0 = no limit.
     *  pressureCb must return -1.0f when APASENSE is not yet calibrated.
     *  APAPUMP skips all pressure-based logic until pressureCb returns >= 0.0.
     *  Required init order: adc.begin() BEFORE pump.begin().
     *  Trigger pressure zero-cal bridge: pump.setPumpStateCallback(
     *      [](bool on){ if (!on) adc.onPumpState(false); }); */
    void enablePressure(float (*pressureCb)(), float maxPressure);

    /** Turn pressure monitoring off/on at runtime, after enablePressure() — e.g. an HMI
     *  setting for installations without a pressure sensor. OFF: no dry-run, high-pressure
     *  or filter-status checks from the next update() on; the last reading and both learned
     *  baselines are cleared (they are re-learned after ON). The stored clean-filter pressure
     *  is kept. An alarm already raised stays until acknowledgeAlarm(). Default: ON.
     *  Saved (since 1.3.0): a saved OFF also wins over a later enablePressure(). */
    void  setPressureEnabled(bool on);
    bool  isPressureEnabled() const;   // false before enablePressure() or after setPressureEnabled(false)

    /** Returns the last calibrated pressure reading. 0.0 before first valid read. */
    float getPressure() const;

    /** Returns true once pressureCb has returned a value >= 0.0 (APASENSE calibrated). */
    bool  isPressureCalibrated() const;

    // ---- Filter status (requires enablePressure()) --------------------------

    /** Rise above the clean pressure for FILTER_FILLING / FILTER_BACKWASH_NEEDED (bar).
     *  Defaults: APAPUMP_FILTER_WARN_DELTA 0.4, APAPUMP_FILTER_BACKWASH_DELTA 0.8. */
    void         setFilterThresholds(float warningDelta, float backwashDelta);

    /** Call after every backwash / filter clean. Clears the stored clean pressure and
     *  restarts the baseline; the next ~80 s of running (solar valve closed) learns the new
     *  clean pressure and saves it to EEPROM. With the pump off, it waits for the next run.
     *  On a first install the clean pressure is learned the same way automatically. */
    void         learnCleanPressure();

    /** Set the clean pressure by hand (bar, saved to EEPROM). 0 = forget it — the current
     *  baseline is then taken as the clean pressure on the next pressure sample. */
    void         setCleanPressure(float bar);
    float        getCleanPressure() const;   // 0.0 = not learned yet

    /** FILTER_CLEAN / FILTER_FILLING / FILTER_BACKWASH_NEEDED from the baseline's rise above the
     *  clean pressure. FILTER_UNKNOWN while no clean pressure or no baseline exists (after boot:
     *  until ~80 s of running). Keeps its value while the pump is stopped. Status only — no alarm. */
    FilterStatus getFilterStatus() const;

    // ---- Filtration tracking ------------------------------------------------

    /** Set daily pump runtime target in minutes. Overrides dailyTargetCb from begin().
     *  0 = use callback. Catch-up logic activates when solar is enabled AND target is set. */
    void     setDailyTarget(uint16_t minutes);
    uint16_t getDailyRuntimeMinutes() const;
    bool     isDailyTargetMet() const;
    void     resetDailyCounter();

    /** Register a Unix epoch callback for real midnight reset.
     *  Without it: millis() 24-hour rollover is used instead. */
    void setMidnightCallback(uint32_t (*epochCb)());

    // ---- Phase 2: freeze protection, pressure safety, flow, catch-up --------

    /** Enable freeze protection: pump cycles ON/OFF when pool temp < thresholdC.
     *  Cycle: onMin on, offMin rest (default 5 min / 10 min; 1..255, 0 counts as 1). The real run is
     *  at least the min run time (setMinRunTime(), default 5 min), the real rest at least 1 min.
     *  Dry-run interlock: if pressure is enabled and calibrated and EMA shows no flow,
     *  freeze protection is suppressed (pipes drained — forcing pump on would damage motor).
     *  tempCb returns °C; return -127.0f (or -1.0f) when the sensor is not ready. Readings below
     *  0 °C are valid. An invalid reading never ends an active protection — it ends only on a
     *  valid reading >= thresholdC + APAPUMP_FREEZE_HYST_C. */
    void enableFreezeProtection(float (*tempCb)(),
                                float   thresholdC = APAPUMP_FREEZE_THRESHOLD_C,
                                uint8_t onMin      = APAPUMP_FREEZE_ON_MIN,
                                uint8_t offMin     = APAPUMP_FREEZE_OFF_MIN);

    /** Change the freeze cycle at any time, also while protection runs (1.5.0). Acts at once: the
     *  running phase is measured against the new time from its start (a shorter rest that has already
     *  passed starts the pump now). 1..255 min, 0 counts as 1. Not saved: set it again after boot. */
    void setFreezeCycle(uint8_t onMin, uint8_t offMin);

    /** Enable a SUDDEN-rise alarm at peakPct % above the learned pressure baseline.
     *  Example: setPressurePeakAlarm(20) fires PUMP_ALARM_HIGH_PRESSURE when pressure
     *  exceeds baseline × 1.20 (e.g. a valve closed while running). The baseline follows
     *  slow changes, so this does NOT detect a clogging filter — use getFilterStatus().
     *  Turning a multiport valve while running can trip it. Requires enablePressure(). 0 = disable. */
    void setPressurePeakAlarm(uint8_t peakPct = 20);

    /** Register a flow switch callback (hardware stub — for future installation).
     *  cb returns true when flow is confirmed. PUMP_ALARM_NO_FLOW fires if false
     *  after the settle window. Pass nullptr to disable. */
    void setFlowCallback(bool (*cb)());

    /** Restrict daily catch-up runtime to a specific hour window (requires setMidnightCallback()).
     *  Example: setCatchupWindow(8, 20) allows catch-up only between 08:00 and 20:00.
     *  Window wraps midnight if startHour > endHour. Silently ignored without RTC. */
    void setCatchupWindow(uint8_t startHour, uint8_t endHour);

private:
    // ---- Relay hardware -----------------------------------------------------
    uint8_t _id[4];       // relay resource IDs: [0]=pump [1]=uvc [2]=aux [3]=valve
                          // DIRECT: Arduino pin numbers | PCF: bit indices (P0–P7)
    uint8_t _pcfAddr;     // PCF 7-bit I2C address (PCF mode only)
    uint8_t _pcfState;    // current PCF byte: HIGH bit = relay ON; 0x00 = all OFF

    // ---- Packed flags (5 bytes) ---------------------------------------------
    struct {
        // byte 1
        uint8_t ready             : 1;  // true after begin()
        uint8_t usePcf            : 1;  // true = PCF I2C mode, false = DIRECT GPIO
        uint8_t activeLow         : 1;  // DIRECT mode: relay energised by LOW
        uint8_t uvcEnabled        : 1;
        uint8_t auxEnabled        : 1;
        uint8_t solarEnabled      : 1;
        uint8_t solarValveEnabled : 1;  // useValve=true in enableSolar()
        uint8_t pressureEnabled   : 1;
        // byte 2
        uint8_t currentEnabled    : 1;
        uint8_t solarDayNight     : 1;
        uint8_t midnightEnabled   : 1;
        uint8_t manualAutoReset   : 1;
        uint8_t alarmActive       : 1;
        uint8_t solarSafetyActive : 1;  // solar safety override (Priority 0) in effect
        uint8_t baselineReady     : 1;  // current EMA cold-start gate passed
        uint8_t dailyTargetMet    : 1;
        // byte 3
        uint8_t solarRunning        : 1;  // solar logic is currently commanding pump on (hysteresis)
        uint8_t auxRunning          : 1;  // AUX relay is currently on
        uint8_t freezeEnabled       : 1;
        uint8_t freezeActive        : 1;  // freeze protection currently forcing pump on
        uint8_t freezeCycleOn       : 1;  // freeze cycle: currently in run phase (not rest)
        uint8_t pressurePeakEnabled : 1;  // overpressure alarm armed
        uint8_t flowEnabled         : 1;  // flow switch callback registered
        uint8_t catchupWindow       : 1;  // catch-up restricted to a time window
        // byte 4
        uint8_t solarMode           : 2;  // SolarMode
        uint8_t auxMode             : 2;  // AuxMode
        uint8_t solarDrive          : 1;  // SolarDrive
        uint8_t savedSettings       : 1;  // valid saved settings loaded at begin()
        uint8_t solarSensorFault    : 1;  // collector or pool reading invalid while solar is on
        uint8_t solarHeating        : 1;  // solarRunning because of heating (not cooling)
        // byte 5 (1.4.0)
        uint8_t uvcControl          : 1;  // enableUVCControl() (smart mode) instead of the follower
        uint8_t uvcUserOff          : 1;  // saved setUVCEnabled(false)
        uint8_t uvcMeasure          : 2;  // current-step measurement phase (0 idle, 1 before, 2 wait, 3 after)
        uint8_t uvcHealth           : 2;  // UvcHealth
        uint8_t uvcLearnN           : 2;  // valid steps learned so far (0..APAPUMP_UVC_LEARN_STARTS)
    } _flags;

    uint8_t  _relayBits;     // DIRECT mode: bit mask tracking relay states (bit 0–3 = pump/uvc/aux/valve)

    // ---- State --------------------------------------------------------------
    ManualMode _manualMode;
    PumpState  _pumpState;
    PumpAlarm  _activeAlarm;

    // ---- Callbacks ----------------------------------------------------------
    bool     (*_scheduleCb)();
    bool     (*_externalRequestCb)();
    uint16_t (*_dailyTargetCb)();
    void     (*_stateChangeCb)(bool);
    void     (*_alarmCb)(PumpAlarm);
    void     (*_statusCb)(const __FlashStringHelper*);
    float    (*_solarTempCb)();
    float    (*_poolTempCb)();
    uint32_t (*_solarEpochCb)();
    uint32_t (*_midnightCb)();
    float    (*_pressureCb)();
    float    (*_currentCb)();

    // ---- Timing config ------------------------------------------------------
    uint16_t _minRunTimeSec;
    uint16_t _uvcPreDelayS;
    uint16_t _uvcPostDelayS;
    uint16_t _auxStartDelayS;
    uint16_t _auxStopLeadS;
    uint16_t _manualTimeoutMin;

    // ---- Solar config -------------------------------------------------------
    float    _solarStartDelta;
    float    _solarStopDelta;
    float    _solarMaxPoolTemp;
    float    _solarCoolDelta;
    float    _solarSafetyTemp;
    ValveMode _solarValveMode;
    uint16_t _solarPulseDurationMs;
    uint8_t  _solarDayStartHour;
    uint8_t  _solarNightStartHour;

    // ---- Timestamps ---------------------------------------------------------
    uint32_t _pumpStartMs;
    uint32_t _pumpStopMs;        // STOPPING: AUX-off time; after pump off: pump-off time
    uint32_t _uvcOnMs;
    uint32_t _manualSetMs;
    uint32_t _lastEmaMs;            // shared 10 s tick: current EMA + pressure EMA
    uint32_t _lastMidnightMs;
    uint32_t _lastReminderMs;    // last manual-mode reminder message timestamp

    // ---- Daily tracking -----------------------------------------------------
    uint16_t _dailyTargetMin;
    uint16_t _dailyRuntimeMin;
    uint16_t _yesterdayRuntimeMin;
    uint32_t _lastAccumMs;    // runtime accumulation timestamp (per-instance, not static)
    uint16_t _lastEpochDay;   // last seen RTC day number; 0xFFFF = not yet initialised

    // ---- Pressure -----------------------------------------------------------
    float _maxPressure;
    float _cleanPressure;
    float _filterWarningDelta;
    float _filterBackwashDelta;
    float _lastPressure;

    // ---- Current EMA --------------------------------------------------------
    float   _currentEma;
    uint8_t _currentSampleCount;

    // ---- Pressure EMA (dual: valve-closed baseline / solar-valve-open baseline) ---
    float   _pressureEmaNormal;       // EMA while solar valve is closed
    float   _pressureEmaSolar;        // EMA while solar valve is open (higher due to head)
    uint8_t _pressureEmaCountNormal;  // cold-start sample counter for normal EMA
    uint8_t _pressureEmaCountSolar;   // cold-start sample counter for solar EMA
    uint8_t _pressurePeakPct;         // overpressure alarm threshold % above EMA (0 = disabled)

    // ---- Freeze protection --------------------------------------------------
    float  (*_freezeTempCb)();        // pool/pipe temperature callback (°C; -1.0f = not ready)
    float    _freezeThresholdC;       // freeze protection activates below this temperature
    uint8_t  _freezeOnMin;            // freeze cycle: run phase (min, 1..255) (1.5.0)
    uint8_t  _freezeOffMin;           // freeze cycle: rest phase (min, 1..255) (1.5.0)

    // ---- Heater / valve -----------------------------------------------------
    bool   (*_heaterPermitCb)();      // heater allowed while true (nullptr = always)
    uint8_t  _heaterTargetC;          // HEATER_FULL target (°C)
    bool     _pressureUserOff;        // saved setPressureEnabled(false); survives enablePressure()
    uint32_t _auxChangeMs;            // last heater on/off change (min ON/OFF guard)
    uint32_t _valveChangeMs;          // last valve change (pressure settle)

    // ---- UVC lamp control (1.4.0) -------------------------------------------
    UvcPermit (*_uvcPermitCb)();      // nullptr = UVC_ALLOW
    // Every lamp event goes through _uvcHook, set only by enableUVC() / enableUVCControl():
    // a sketch without a UVC lamp links none of the lamp code (counters, EEPROM block, smart mode).
    enum : uint8_t { UVC_EV_TICK, UVC_EV_BEGIN, UVC_EV_STOP, UVC_EV_MINUTES };
    void     (*_uvcHook)(ApaPump*, uint8_t ev, uint32_t arg);
    uint32_t _uvcChangeMs;            // last lamp switch (min ON/OFF, current settle, measure window)
    uint16_t _uvcStartDelayS;         // smart mode: lamp on this long after the pump start
    uint8_t  _uvcMinOnMin;
    uint8_t  _uvcMinOffMin;
    uint8_t  _uvcOnMin;               // lamp minutes not yet added to _uvcHours (< 60)
    uint16_t _uvcHours;               // saved
    uint16_t _uvcStarts;              // saved
    uint16_t _uvcStepmA;              // learned lamp current step (mA, saved); 0 = not learned
    uint16_t _uvcBeforemA;            // measure window: average before the switch-on
    uint32_t _uvcMeasureMs;           // start of the current measure phase
    float    _uvcAvgSum;              // running sum of the current measure window
    uint8_t  _uvcAvgN;                // readings in the current measure window

    // ---- Flow switch (stub) -------------------------------------------------
    bool   (*_flowCb)();              // returns true when flow is confirmed

    // ---- Catch-up window ----------------------------------------------------
    uint8_t _catchupStartHour;        // catch-up allowed from this hour (inclusive)
    uint8_t _catchupEndHour;          // catch-up allowed until this hour (exclusive)

    // ---- EEPROM layout (15 bytes at APAPUMP_EEPROM_ADDR) --------------------
    struct __attribute__((packed)) EepromData {
        uint16_t magic;                // 0xA55A
        uint8_t  version;              // config version — mismatch resets to defaults
        uint16_t dailyTargetMin;
        uint16_t yesterdayRuntimeMin;
        uint16_t minRunTimeSec;
        uint16_t cleanPressure100;     // bar × 100; 0 = not learned
        uint8_t  settings;             // b0 pressure ON, b1-2 SolarMode, b3-4 AuxMode, b5 UVC OFF (1.4.0)
        uint8_t  solarMaxPoolC;        // 0 = no limit
        uint8_t  heaterTargetC;
        uint8_t  checksum;             // byte sum of preceding fields
    };
    static constexpr uint16_t EEPROM_MAGIC   = 0xA55A;
    static constexpr uint8_t  EEPROM_VERSION = 2;   // 2 = 1.3.0 (solar/heater/pressure settings)

    // ---- UVC lamp block (10 bytes at APAPUMP_UVC_EEPROM_ADDR, own magic, 1.4.0) ---
    // Separate from EepromData so adding it does not reset the saved settings.
    struct __attribute__((packed)) UvcEepromData {
        uint16_t magic;                // 0xA5C5
        uint8_t  version;
        uint16_t hours;
        uint16_t starts;
        uint16_t stepmA;               // learned lamp current step, 0 = not learned
        uint8_t  checksum;             // byte sum of preceding fields
    };
    static constexpr uint16_t UVC_EEPROM_MAGIC   = 0xA5C5;
    static constexpr uint8_t  UVC_EEPROM_VERSION = 1;

    // ---- Private methods ----------------------------------------------------
    void _writePcf();
    void _setRelay(uint8_t idx, bool on);
    bool _isRelayOn(uint8_t idx) const;
    void _startPumpSequence(uint32_t now);
    void _stopPumpSequence(uint32_t now);
    bool _shouldPumpRun();
    bool _solarWantsRun();
    bool _solarActive() const;                 // enableSolar() called, mode not OFF
    bool _solarDaytime() const;                // inside setSolarDayNight() hours (true if none)
    bool _skipAfterRun() const;                // FORCE_OFF or a latched pump alarm: stop without the AUX lead
    void _setValve(bool open, uint32_t now);   // stamps _valveChangeMs on a real change
    bool _heaterMode() const;                  // HEATER_SIMPLE or HEATER_FULL
    bool _heaterWanted(uint32_t now) const;    // heater rules incl. min ON/OFF guard
    static bool _tempValid(float t);
    void _updateFollowers(uint32_t now);
    void _updateDailyCounter(uint32_t now);
    void _updateCurrentEma();
    void _updatePressureEma();
    void _checkManualTimeout(uint32_t now);
    void _checkManualReminder(uint32_t now);
    void _fireStatus(const __FlashStringHelper* msg);
    void _loadEEPROM();
    void _saveEEPROM();
    void _updateUVC(uint32_t now);             // smart mode: permit, timing, counters, current step
    static void _uvcSmartHook(ApaPump* self, uint8_t ev, uint32_t arg);
    static void _uvcFollowHook(ApaPump* self, uint8_t ev, uint32_t arg);
    void _uvcCommonEvent(uint8_t ev, uint32_t arg);   // BEGIN (load the lamp block), MINUTES (hours)
    bool _uvcFollower() const;                 // legacy enableUVC() follower active (not smart, not OFF)
    void _uvcSwitch(bool on, uint32_t now);    // lamp relay + switch timestamp
    void _uvcCountStart();                     // starts + 1, saved at once
    void _uvcAddMinutes(uint16_t minutes);     // lamp hours, saved once per full hour
    bool _uvcSample(uint32_t now);             // averaging window: sample; true when the window is full
    void _uvcJudgeStep(int16_t stepmA);        // learn / check the lamp current step
    void _loadUvcEEPROM();
    void _saveUvcEEPROM();
};
