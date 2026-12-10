// APAPUMP — 06_uvc_control
//
// Smart UVC lamp control (1.4.0): more than a lamp wired in parallel with the pump.
//   • The lamp burns only while the pump runs in AUTO — never in still water — and only
//     60 s after the pump start, when the water really flows.
//   • Your permit callback decides WHEN UV is useful (here: the filtration schedule, not
//     during a shock). Once on, the lamp stays on at least 30 min and rests at least 10 min:
//     fewer starts = longer lamp life.
//   • UVC ON/OFF is saved. OFF keeps the lamp dark, e.g. while the UV unit is serviced.
//   • Lamp hours and starts are counted and saved — replace the lamp by hours / season.
//   • With pump AND lamp on one current sensor, the library learns the lamp's current step
//     and reports a dead lamp, ballast, fuse or cable (getUVCHealth()).
//
// Wiring: APA HMI board (PCF8574AT 0x3C: pump P0, UVC lamp P1). The UV ballast and the pump
// share the current sensor (e.g. APASENSE + ACS712) — lamps below ~20 W are too small to see.

#include <Wire.h>
#include <APAPUMP.h>

ApaPump pump;

// Replace with your own sources.
bool  scheduleOn()   { return false; }   // e.g. gui.isTimerActive(minuteOfDay)
bool  shockRunning() { return false; }   // e.g. dose.isShockActive()
float pumpCurrent()  { return -1.0f; }   // e.g. adc.getCurrent()  (A RMS, -1.0f = not ready)

// When is UV useful? UVC_DENY waits for the lamp's minimum ON time (a slot ended),
// UVC_DENY_NOW switches it off at once (a shock must not lose chlorine in the lamp).
UvcPermit uvcPermit() {
    if (shockRunning()) return UVC_DENY_NOW;
    return scheduleOn() ? UVC_ALLOW : UVC_DENY;
}

void setup() {
    Serial.begin(115200);
    Wire.begin();

    pump.setCurrentCallback(pumpCurrent);     // also enables lamp failure detection
    pump.enableUVCControl(60, 30, 10);        // start 60 s after the pump, min ON 30 min, min OFF 10 min
    pump.setUVCPermitCallback(uvcPermit);
    pump.begin(scheduleOn);

    if (!pump.hasSavedSettings()) pump.setUVCEnabled(false);   // first boot: OFF until a lamp is fitted
    pump.setStatusCallback([](const __FlashStringHelper* m) { Serial.println(m); });

    Serial.println(F("Send 1 = UVC ON, 0 = UVC OFF, r = reset after a lamp change"));
}

void loop() {
    pump.update();

    if (Serial.available()) {
        char c = Serial.read();
        if (c == '1') pump.setUVCEnabled(true);
        if (c == '0') pump.setUVCEnabled(false);
        if (c == 'r') pump.resetUVCLamp();
    }

    static uint32_t last = 0;
    if (millis() - last >= 5000UL) {
        last = millis();
        Serial.print(F("pump "));   Serial.print(pump.isRunning()    ? F("ON") : F("off"));
        Serial.print(F(" UVC "));   Serial.print(!pump.isUVCEnabled() ? F("OFF") :
                                                  pump.isUVCOn()      ? F("on") : F("idle"));
        Serial.print(F(" lamp "));  Serial.print(pump.getUVCLampHours()); Serial.print(F(" h "));
        Serial.print(pump.getUVCStarts()); Serial.print(F(" starts"));
        Serial.print(F(" health "));
        switch (pump.getUVCHealth()) {
            case UVC_HEALTH_OK:         Serial.print(F("OK")); break;
            case UVC_HEALTH_NO_CURRENT: Serial.print(F("NO CURRENT")); break;
            default:                    Serial.print(F("unknown")); break;
        }
        float a = pump.getUVCLampCurrent();
        if (a >= 0.0f) { Serial.print(F(" (")); Serial.print(a, 2); Serial.print(F(" A)")); }
        Serial.println();
    }
}
