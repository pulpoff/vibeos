/* Diagnostic trouble codes (obd-dtc.h). Every description here is written for this app. */
#include "obd-dtc.h"

#include <glib/gi18n.h>
#include <stdio.h>
#include <string.h>

gboolean
obd_dtc_format (guint8 a, guint8 b, char out[6])
{
  static const char systems[] = "PCBU";

  if (a == 0 && b == 0) {
    out[0] = 0;
    return FALSE;
  }
  out[0] = systems[a >> 6];
  out[1] = '0' + ((a >> 4) & 3);
  g_snprintf (out + 2, 4, "%X%02X", a & 0x0f, b);
  return TRUE;
}

int
obd_dtc_parse (const char *code)
{
  const char *systems = "PCBU";
  const char *s;
  unsigned int rest;

  if (!code || strlen (code) != 5 || !(s = strchr (systems, g_ascii_toupper (code[0]))) || code[1] < '0'
      || code[1] > '3')
    return -1;
  for (int i = 2; i < 5; i++)
    if (!g_ascii_isxdigit (code[i]))
      return -1;
  sscanf (code + 2, "%3x", &rest);
  return (int) (s - systems) << 14 | (code[1] - '0') << 12 | (int) rest;
}

/* ---- the families: one entry stands for a run of codes ---- */

typedef enum {
  F_ONE,      /* one code: `name` */
  F_SENSOR5,  /* `name` circuit; range or performance; low; high; intermittent */
  F_SENSOR4,  /* the first four of those */
  F_CONTROL3, /* `name` control circuit; low; high */
  F_CYL,      /* one per cylinder from 1: `name` with %d */
  F_INJ3,     /* per cylinder, three: injector circuit low; high; contribution or balance */
  F_O2,       /* per bank and sensor, six: oxygen sensor circuit; low voltage; high voltage; slow response; no activity;
               * heater circuit. `name` is "B1S1" */
  F_O2HEAT,   /* per bank and sensor, three: heater control circuit; low; high */
  F_SOLENOID, /* five: `name`; performance or stuck off; stuck on; electrical; intermittent */
  F_COIL,     /* two per coil A, B, C ...: primary control circuit low; high */
} Family;

typedef struct {
  guint16     first;
  guint8      count;
  Family      family;
  const char *name;
} Entry;

/* P codes: the two bytes' value, 0x0000-0x3fff */
static const Entry powertrain[] = {
  { 0x0010, 1, F_ONE, "Intake camshaft position actuator circuit, bank 1" },
  { 0x0011, 1, F_ONE, "Intake camshaft timing over-advanced or system performance, bank 1" },
  { 0x0012, 1, F_ONE, "Intake camshaft timing over-retarded, bank 1" },
  { 0x0013, 1, F_ONE, "Exhaust camshaft position actuator circuit, bank 1" },
  { 0x0014, 1, F_ONE, "Exhaust camshaft timing over-advanced or system performance, bank 1" },
  { 0x0015, 1, F_ONE, "Exhaust camshaft timing over-retarded, bank 1" },
  { 0x0016, 1, F_ONE, "Crankshaft and camshaft position do not agree, bank 1 sensor A" },
  { 0x0017, 1, F_ONE, "Crankshaft and camshaft position do not agree, bank 1 sensor B" },
  { 0x0018, 1, F_ONE, "Crankshaft and camshaft position do not agree, bank 2 sensor A" },
  { 0x0019, 1, F_ONE, "Crankshaft and camshaft position do not agree, bank 2 sensor B" },
  { 0x0020, 1, F_ONE, "Intake camshaft position actuator circuit, bank 2" },
  { 0x0021, 1, F_ONE, "Intake camshaft timing over-advanced or system performance, bank 2" },
  { 0x0022, 1, F_ONE, "Intake camshaft timing over-retarded, bank 2" },
  { 0x0023, 1, F_ONE, "Exhaust camshaft position actuator circuit, bank 2" },
  { 0x0024, 1, F_ONE, "Exhaust camshaft timing over-advanced or system performance, bank 2" },
  { 0x0025, 1, F_ONE, "Exhaust camshaft timing over-retarded, bank 2" },
  { 0x0030, 3, F_O2HEAT, "B1S1" },
  { 0x0036, 3, F_O2HEAT, "B1S2" },
  { 0x0042, 3, F_O2HEAT, "B1S3" },
  { 0x0050, 3, F_O2HEAT, "B2S1" },
  { 0x0056, 3, F_O2HEAT, "B2S2" },
  { 0x0062, 3, F_O2HEAT, "B2S3" },
  { 0x0068, 1, F_ONE, "Manifold pressure or air flow does not agree with the throttle position" },
  { 0x0070, 5, F_SENSOR5, "Ambient air temperature sensor" },
  { 0x0087, 1, F_ONE, "Fuel rail or system pressure too low" },
  { 0x0088, 1, F_ONE, "Fuel rail or system pressure too high" },
  { 0x0089, 1, F_ONE, "Fuel pressure regulator 1 performance" },
  { 0x0090, 3, F_CONTROL3, "Fuel pressure regulator 1" },
  { 0x0093, 1, F_ONE, "Fuel system large leak detected" },
  { 0x0094, 1, F_ONE, "Fuel system small leak detected" },
  { 0x0095, 5, F_SENSOR5, "Intake air temperature sensor 2" },
  { 0x0100, 5, F_SENSOR5, "Mass air flow sensor A" },
  { 0x0105, 5, F_SENSOR5, "Manifold absolute pressure or barometric pressure sensor" },
  { 0x0110, 5, F_SENSOR5, "Intake air temperature sensor 1" },
  { 0x0115, 5, F_SENSOR5, "Engine coolant temperature sensor 1" },
  { 0x0120, 5, F_SENSOR5, "Throttle or pedal position sensor A" },
  { 0x0125, 1, F_ONE, "Coolant temperature too low for closed-loop fuel control" },
  { 0x0126, 1, F_ONE, "Coolant temperature too low for stable operation" },
  { 0x0127, 1, F_ONE, "Intake air temperature too high" },
  { 0x0128, 1, F_ONE, "Coolant thermostat: coolant stays below the thermostat's regulating temperature" },
  { 0x0129, 1, F_ONE, "Barometric pressure too low" },
  { 0x0130, 6, F_O2, "B1S1" },
  { 0x0136, 6, F_O2, "B1S2" },
  { 0x0142, 6, F_O2, "B1S3" },
  { 0x0150, 6, F_O2, "B2S1" },
  { 0x0156, 6, F_O2, "B2S2" },
  { 0x0162, 6, F_O2, "B2S3" },
  { 0x0169, 1, F_ONE, "Fuel composition not as expected" },
  { 0x0170, 1, F_ONE, "Fuel trim out of range, bank 1" },
  { 0x0171, 1, F_ONE, "System too lean, bank 1" },
  { 0x0172, 1, F_ONE, "System too rich, bank 1" },
  { 0x0173, 1, F_ONE, "Fuel trim out of range, bank 2" },
  { 0x0174, 1, F_ONE, "System too lean, bank 2" },
  { 0x0175, 1, F_ONE, "System too rich, bank 2" },
  { 0x0176, 1, F_ONE, "Fuel composition sensor circuit" },
  { 0x0177, 1, F_ONE, "Fuel composition sensor circuit range or performance" },
  { 0x0178, 1, F_ONE, "Fuel composition sensor circuit low" },
  { 0x0179, 1, F_ONE, "Fuel composition sensor circuit high" },
  { 0x0180, 5, F_SENSOR5, "Fuel temperature sensor A" },
  { 0x0185, 5, F_SENSOR5, "Fuel temperature sensor B" },
  { 0x0190, 5, F_SENSOR5, "Fuel rail pressure sensor A" },
  { 0x0195, 5, F_SENSOR5, "Engine oil temperature sensor" },
  { 0x0200, 1, F_ONE, "Injector circuit" },
  { 0x0201, 12, F_CYL, "Injector circuit, cylinder %d" },
  { 0x0213, 1, F_ONE, "Cold start injector 1" },
  { 0x0214, 1, F_ONE, "Cold start injector 2" },
  { 0x0215, 1, F_ONE, "Engine shutoff solenoid" },
  { 0x0216, 1, F_ONE, "Injector or injection timing control circuit" },
  { 0x0217, 1, F_ONE, "Engine coolant over temperature" },
  { 0x0218, 1, F_ONE, "Transmission fluid over temperature" },
  { 0x0219, 1, F_ONE, "Engine overspeed" },
  { 0x0220, 5, F_SENSOR5, "Throttle or pedal position sensor B" },
  { 0x0225, 5, F_SENSOR5, "Throttle or pedal position sensor C" },
  { 0x0230, 3, F_CONTROL3, "Fuel pump primary" },
  { 0x0234, 1, F_ONE, "Turbocharger or supercharger overboost, A" },
  { 0x0235, 5, F_SENSOR5, "Turbocharger or supercharger boost sensor A" },
  { 0x0243, 4, F_SENSOR4, "Turbocharger wastegate solenoid A" },
  { 0x0261, 36, F_INJ3, NULL },
  { 0x0298, 1, F_ONE, "Engine oil over temperature" },
  { 0x0299, 1, F_ONE, "Turbocharger or supercharger underboost, A" },
  { 0x0300, 1, F_ONE, "Random or multiple cylinder misfire detected" },
  { 0x0301, 12, F_CYL, "Misfire detected, cylinder %d" },
  { 0x0313, 1, F_ONE, "Misfire detected with low fuel" },
  { 0x0314, 1, F_ONE, "Single cylinder misfire, cylinder not known" },
  { 0x0315, 1, F_ONE, "Crankshaft position system variation not learned" },
  { 0x0316, 1, F_ONE, "Misfire detected on startup, first 1000 revolutions" },
  { 0x0320, 1, F_ONE, "Ignition or distributor engine speed input circuit" },
  { 0x0321, 1, F_ONE, "Ignition or distributor engine speed input circuit range or performance" },
  { 0x0322, 1, F_ONE, "Ignition or distributor engine speed input circuit, no signal" },
  { 0x0323, 1, F_ONE, "Ignition or distributor engine speed input circuit intermittent" },
  { 0x0325, 5, F_SENSOR5, "Knock sensor 1 (bank 1 or single sensor)" },
  { 0x0330, 5, F_SENSOR5, "Knock sensor 2 (bank 2)" },
  { 0x0335, 5, F_SENSOR5, "Crankshaft position sensor A" },
  { 0x0340, 5, F_SENSOR5, "Camshaft position sensor A, bank 1 or single sensor" },
  { 0x0345, 5, F_SENSOR5, "Camshaft position sensor A, bank 2" },
  { 0x0350, 1, F_ONE, "Ignition coil primary or secondary circuit" },
  { 0x0351, 12, F_CYL, "Ignition coil %d primary or secondary circuit" },
  { 0x0365, 5, F_SENSOR5, "Camshaft position sensor B, bank 1" },
  { 0x0390, 5, F_SENSOR5, "Camshaft position sensor B, bank 2" },
  { 0x0400, 1, F_ONE, "Exhaust gas recirculation flow" },
  { 0x0401, 1, F_ONE, "Exhaust gas recirculation flow too low" },
  { 0x0402, 1, F_ONE, "Exhaust gas recirculation flow too high" },
  { 0x0403, 1, F_ONE, "Exhaust gas recirculation control circuit" },
  { 0x0404, 1, F_ONE, "Exhaust gas recirculation control circuit range or performance" },
  { 0x0405, 1, F_ONE, "Exhaust gas recirculation sensor A circuit low" },
  { 0x0406, 1, F_ONE, "Exhaust gas recirculation sensor A circuit high" },
  { 0x0407, 1, F_ONE, "Exhaust gas recirculation sensor B circuit low" },
  { 0x0408, 1, F_ONE, "Exhaust gas recirculation sensor B circuit high" },
  { 0x0410, 1, F_ONE, "Secondary air injection system" },
  { 0x0411, 1, F_ONE, "Secondary air injection system: flow not as expected" },
  { 0x0412, 1, F_ONE, "Secondary air injection switching valve A circuit" },
  { 0x0413, 1, F_ONE, "Secondary air injection switching valve A circuit open" },
  { 0x0414, 1, F_ONE, "Secondary air injection switching valve A circuit shorted" },
  { 0x0418, 1, F_ONE, "Secondary air injection pump relay A circuit" },
  { 0x0420, 1, F_ONE, "Catalyst system efficiency below threshold, bank 1" },
  { 0x0421, 1, F_ONE, "Warm-up catalyst efficiency below threshold, bank 1" },
  { 0x0422, 1, F_ONE, "Main catalyst efficiency below threshold, bank 1" },
  { 0x0423, 1, F_ONE, "Heated catalyst efficiency below threshold, bank 1" },
  { 0x0424, 1, F_ONE, "Heated catalyst temperature below threshold, bank 1" },
  { 0x0425, 4, F_SENSOR4, "Catalyst temperature sensor, bank 1" },
  { 0x0430, 1, F_ONE, "Catalyst system efficiency below threshold, bank 2" },
  { 0x0431, 1, F_ONE, "Warm-up catalyst efficiency below threshold, bank 2" },
  { 0x0432, 1, F_ONE, "Main catalyst efficiency below threshold, bank 2" },
  { 0x0433, 1, F_ONE, "Heated catalyst efficiency below threshold, bank 2" },
  { 0x0434, 1, F_ONE, "Heated catalyst temperature below threshold, bank 2" },
  { 0x0440, 1, F_ONE, "Evaporative emission system" },
  { 0x0441, 1, F_ONE, "Evaporative emission system: purge flow not as expected" },
  { 0x0442, 1, F_ONE, "Evaporative emission system: small leak detected" },
  { 0x0443, 1, F_ONE, "Evaporative emission system purge control valve circuit" },
  { 0x0444, 1, F_ONE, "Evaporative emission system purge control valve circuit open" },
  { 0x0445, 1, F_ONE, "Evaporative emission system purge control valve circuit shorted" },
  { 0x0446, 1, F_ONE, "Evaporative emission system vent control circuit" },
  { 0x0447, 1, F_ONE, "Evaporative emission system vent control circuit open" },
  { 0x0448, 1, F_ONE, "Evaporative emission system vent control circuit shorted" },
  { 0x0449, 1, F_ONE, "Evaporative emission system vent valve or solenoid circuit" },
  { 0x0450, 5, F_SENSOR5, "Evaporative emission system pressure sensor" },
  { 0x0455, 1, F_ONE, "Evaporative emission system: large leak detected" },
  { 0x0456, 1, F_ONE, "Evaporative emission system: very small leak detected" },
  { 0x0457, 1, F_ONE, "Evaporative emission system leak: fuel cap loose or off" },
  { 0x0458, 1, F_ONE, "Evaporative emission system purge valve circuit low" },
  { 0x0459, 1, F_ONE, "Evaporative emission system purge valve circuit high" },
  { 0x0460, 5, F_SENSOR5, "Fuel level sensor A" },
  { 0x0470, 5, F_SENSOR5, "Exhaust pressure sensor A" },
  { 0x0480, 1, F_ONE, "Cooling fan 1 control circuit" },
  { 0x0481, 1, F_ONE, "Cooling fan 2 control circuit" },
  { 0x0482, 1, F_ONE, "Cooling fan 3 control circuit" },
  { 0x0491, 1, F_ONE, "Secondary air injection system, bank 1" },
  { 0x0492, 1, F_ONE, "Secondary air injection system, bank 2" },
  { 0x0496, 1, F_ONE, "Evaporative emission system: purge flow too high" },
  { 0x0497, 1, F_ONE, "Evaporative emission system: purge flow too low" },
  { 0x0500, 1, F_ONE, "Vehicle speed sensor A" },
  { 0x0501, 1, F_ONE, "Vehicle speed sensor A range or performance" },
  { 0x0502, 1, F_ONE, "Vehicle speed sensor A circuit low" },
  { 0x0503, 1, F_ONE, "Vehicle speed sensor A intermittent, erratic or high" },
  { 0x0505, 1, F_ONE, "Idle air control system" },
  { 0x0506, 1, F_ONE, "Idle speed lower than expected" },
  { 0x0507, 1, F_ONE, "Idle speed higher than expected" },
  { 0x0508, 1, F_ONE, "Idle air control system circuit low" },
  { 0x0509, 1, F_ONE, "Idle air control system circuit high" },
  { 0x0510, 1, F_ONE, "Closed throttle position switch" },
  { 0x0520, 4, F_SENSOR4, "Engine oil pressure sensor or switch" },
  { 0x0524, 1, F_ONE, "Engine oil pressure too low" },
  { 0x0530, 4, F_SENSOR4, "A/C refrigerant pressure sensor A" },
  { 0x0534, 1, F_ONE, "A/C refrigerant charge lost" },
  { 0x0544, 4, F_SENSOR4, "Exhaust gas temperature sensor, bank 1 sensor 1" },
  { 0x0560, 1, F_ONE, "System voltage" },
  { 0x0561, 1, F_ONE, "System voltage unstable" },
  { 0x0562, 1, F_ONE, "System voltage low" },
  { 0x0563, 1, F_ONE, "System voltage high" },
  { 0x0571, 1, F_ONE, "Brake switch A circuit" },
  { 0x0600, 1, F_ONE, "Serial communication link" },
  { 0x0601, 1, F_ONE, "Control module memory checksum error" },
  { 0x0602, 1, F_ONE, "Control module programming error" },
  { 0x0603, 1, F_ONE, "Control module keep-alive memory error" },
  { 0x0604, 1, F_ONE, "Control module random access memory error" },
  { 0x0605, 1, F_ONE, "Control module read-only memory error" },
  { 0x0606, 1, F_ONE, "Control module processor" },
  { 0x0607, 1, F_ONE, "Control module performance" },
  { 0x0620, 1, F_ONE, "Generator control circuit" },
  { 0x0621, 1, F_ONE, "Generator lamp control circuit" },
  { 0x0622, 1, F_ONE, "Generator field control circuit" },
  { 0x0627, 1, F_ONE, "Fuel pump A control circuit open" },
  { 0x0630, 1, F_ONE, "VIN not programmed or does not match, engine control module" },
  { 0x0641, 1, F_ONE, "Sensor reference voltage A circuit open" },
  { 0x0650, 1, F_ONE, "Check engine light control circuit" },
  { 0x0670, 1, F_ONE, "Glow plug control module circuit" },
  { 0x0671, 8, F_CYL, "Glow plug circuit, cylinder %d" },
  { 0x0685, 1, F_ONE, "Engine control module power relay control circuit open" },
  { 0x0700, 1, F_ONE, "Transmission control system: the transmission module asks for the check engine light" },
  { 0x0705, 5, F_SENSOR5, "Transmission range sensor A (PRNDL input)" },
  { 0x0710, 5, F_SENSOR5, "Transmission fluid temperature sensor A" },
  { 0x0715, 5, F_SENSOR5, "Input or turbine speed sensor A" },
  { 0x0720, 5, F_SENSOR5, "Output speed sensor" },
  { 0x0725, 1, F_ONE, "Engine speed input circuit" },
  { 0x0726, 1, F_ONE, "Engine speed input circuit range or performance" },
  { 0x0727, 1, F_ONE, "Engine speed input circuit, no signal" },
  { 0x0728, 1, F_ONE, "Engine speed input circuit intermittent" },
  { 0x0729, 1, F_ONE, "Gear 6 incorrect ratio" },
  { 0x0730, 1, F_ONE, "Incorrect gear ratio" },
  { 0x0731, 5, F_CYL, "Gear %d incorrect ratio" },
  { 0x0736, 1, F_ONE, "Reverse incorrect ratio" },
  { 0x0740, 5, F_SOLENOID, "Torque converter clutch solenoid" },
  { 0x0745, 5, F_SOLENOID, "Pressure control solenoid A" },
  { 0x0750, 5, F_SOLENOID, "Shift solenoid A" },
  { 0x0755, 5, F_SOLENOID, "Shift solenoid B" },
  { 0x0760, 5, F_SOLENOID, "Shift solenoid C" },
  { 0x0765, 5, F_SOLENOID, "Shift solenoid D" },
  { 0x0770, 5, F_SOLENOID, "Shift solenoid E" },
  { 0x0775, 5, F_SOLENOID, "Pressure control solenoid B" },
  { 0x0780, 1, F_ONE, "Shift" },
  { 0x0781, 1, F_ONE, "1-2 shift" },
  { 0x0782, 1, F_ONE, "2-3 shift" },
  { 0x0783, 1, F_ONE, "3-4 shift" },
  { 0x0784, 1, F_ONE, "4-5 shift" },
  { 0x0795, 5, F_SOLENOID, "Pressure control solenoid C" },
  { 0x0a80, 1, F_ONE, "Hybrid battery pack: replace it" },
  { 0x2002, 1, F_ONE, "Particulate filter efficiency below threshold, bank 1" },
  { 0x2003, 1, F_ONE, "Particulate filter efficiency below threshold, bank 2" },
  { 0x2004, 1, F_ONE, "Intake manifold runner control stuck open, bank 1" },
  { 0x2096, 1, F_ONE, "Fuel trim after the catalyst: system too lean, bank 1" },
  { 0x2097, 1, F_ONE, "Fuel trim after the catalyst: system too rich, bank 1" },
  { 0x2098, 1, F_ONE, "Fuel trim after the catalyst: system too lean, bank 2" },
  { 0x2099, 1, F_ONE, "Fuel trim after the catalyst: system too rich, bank 2" },
  { 0x20ee, 1, F_ONE, "SCR NOx catalyst efficiency below threshold, bank 1" },
  { 0x2101, 1, F_ONE, "Throttle actuator control motor circuit range or performance" },
  { 0x2135, 1, F_ONE, "Throttle or pedal position sensors A and B do not agree" },
  { 0x2138, 1, F_ONE, "Throttle or pedal position sensors D and E do not agree" },
  { 0x2177, 1, F_ONE, "System too lean away from idle, bank 1" },
  { 0x2178, 1, F_ONE, "System too rich away from idle, bank 1" },
  { 0x2179, 1, F_ONE, "System too lean away from idle, bank 2" },
  { 0x2180, 1, F_ONE, "System too rich away from idle, bank 2" },
  { 0x2187, 1, F_ONE, "System too lean at idle, bank 1" },
  { 0x2188, 1, F_ONE, "System too rich at idle, bank 1" },
  { 0x2189, 1, F_ONE, "System too lean at idle, bank 2" },
  { 0x2190, 1, F_ONE, "System too rich at idle, bank 2" },
  { 0x2195, 1, F_ONE, "Oxygen sensor signal stuck lean, B1S1" },
  { 0x2196, 1, F_ONE, "Oxygen sensor signal stuck rich, B1S1" },
  { 0x2197, 1, F_ONE, "Oxygen sensor signal stuck lean, B2S1" },
  { 0x2198, 1, F_ONE, "Oxygen sensor signal stuck rich, B2S1" },
  { 0x2270, 1, F_ONE, "Oxygen sensor signal stuck lean, B1S2" },
  { 0x2271, 1, F_ONE, "Oxygen sensor signal stuck rich, B1S2" },
  { 0x2272, 1, F_ONE, "Oxygen sensor signal stuck lean, B2S2" },
  { 0x2273, 1, F_ONE, "Oxygen sensor signal stuck rich, B2S2" },
  { 0x2279, 1, F_ONE, "Intake air system leak" },
  { 0x2300, 24, F_COIL, NULL },
  { 0x2401, 1, F_ONE, "Evaporative emission leak detection pump control circuit low" },
  { 0x2402, 1, F_ONE, "Evaporative emission leak detection pump control circuit high" },
  { 0x242f, 1, F_ONE, "Particulate filter restriction: ash accumulation" },
  { 0x244a, 1, F_ONE, "Particulate filter differential pressure too low, bank 1" },
  { 0x244b, 1, F_ONE, "Particulate filter differential pressure too high, bank 1" },
  { 0x2463, 1, F_ONE, "Particulate filter restriction: soot accumulation" },
  { 0x2a00, 1, F_ONE, "Oxygen sensor circuit range or performance, B1S1" },
  { 0x2a03, 1, F_ONE, "Oxygen sensor circuit range or performance, B2S1" },
  { 0x2bad, 1, F_ONE, "NOx emissions too high, cause not known" },
};

static const Entry chassis[] = {
  { 0x0035, 1, F_ONE, "Left front wheel speed sensor circuit" },
  { 0x0040, 1, F_ONE, "Right front wheel speed sensor circuit" },
  { 0x0045, 1, F_ONE, "Left rear wheel speed sensor circuit" },
  { 0x0050, 1, F_ONE, "Right rear wheel speed sensor circuit" },
  { 0x0110, 1, F_ONE, "ABS pump motor circuit" },
  { 0x0121, 1, F_ONE, "ABS valve relay circuit" },
  { 0x0265, 1, F_ONE, "ABS motor relay circuit" },
};

static const Entry network[] = {
  { 0x0001, 1, F_ONE, "High speed CAN communication bus" },
  { 0x0002, 1, F_ONE, "High speed CAN communication bus performance" },
  { 0x0003, 1, F_ONE, "High speed CAN communication bus (+) open" },
  { 0x0073, 1, F_ONE, "Control module communication bus A off" },
  { 0x0074, 1, F_ONE, "Control module communication bus B off" },
  { 0x0100, 1, F_ONE, "Lost communication with the engine control module" },
  { 0x0101, 1, F_ONE, "Lost communication with the transmission control module" },
  { 0x0102, 1, F_ONE, "Lost communication with the transfer case control module" },
  { 0x0103, 1, F_ONE, "Lost communication with the gear shift control module" },
  { 0x0107, 1, F_ONE, "Lost communication with the throttle actuator control module" },
  { 0x0121, 1, F_ONE, "Lost communication with the anti-lock brake system module" },
  { 0x0126, 1, F_ONE, "Lost communication with the steering angle sensor module" },
  { 0x0140, 1, F_ONE, "Lost communication with the body control module" },
  { 0x0151, 1, F_ONE, "Lost communication with the restraints control module" },
  { 0x0155, 1, F_ONE, "Lost communication with the instrument panel cluster" },
  { 0x0164, 1, F_ONE, "Lost communication with the climate control module" },
  { 0x0401, 1, F_ONE, "Invalid data received from the engine control module" },
  { 0x0402, 1, F_ONE, "Invalid data received from the transmission control module" },
  { 0x0415, 1, F_ONE, "Invalid data received from the anti-lock brake system module" },
};

static const char *const sensor_suffix[] = {
  "%s circuit", "%s circuit range or performance", "%s circuit low", "%s circuit high", "%s circuit intermittent",
};
static const char *const control_suffix[] = {
  "%s control circuit", "%s control circuit low", "%s control circuit high",
};
static const char *const o2_suffix[] = {
  "Oxygen sensor circuit, %s", "Oxygen sensor circuit low voltage, %s", "Oxygen sensor circuit high voltage, %s",
  "Oxygen sensor circuit slow response, %s", "Oxygen sensor circuit no activity, %s",
  "Oxygen sensor heater circuit, %s",
};
static const char *const heater_suffix[] = {
  "Oxygen sensor heater control circuit, %s", "Oxygen sensor heater control circuit low, %s",
  "Oxygen sensor heater control circuit high, %s",
};
static const char *const injector_suffix[] = {
  "Injector circuit low, cylinder %d", "Injector circuit high, cylinder %d",
  "Cylinder %d contribution or balance",
};
static const char *const solenoid_suffix[] = {
  "%s", "%s performance or stuck off", "%s stuck on", "%s electrical", "%s intermittent",
};

/* a code's four digits read as a decimal number (P0312: 312), as the standard counts its runs of codes; -1 when a
 * digit is a letter (P0A80) */
static int
decimal (int value)
{
  int d = 0;
  for (int shift = 12; shift >= 0; shift -= 4) {
    int nibble = (value >> shift) & 0xf;
    if (nibble > 9)
      return -1;
    d = d * 10 + nibble;
  }
  return d;
}

/* the description of `value` from `table`, into `buf`; NULL when the table has none */
static const char *
lookup (const Entry *table, guint n, int value, char *buf, gsize size)
{
  int dv = decimal (value);

  for (guint i = 0; i < n; i++) {
    const Entry *e = &table[i];
    int df = decimal (e->first);
    int k = dv >= 0 && df >= 0 ? dv - df : value == e->first ? 0 : -1;
    if (k < 0 || k >= e->count)
      continue;
    switch (e->family) {
    case F_ONE:      return e->name;
    case F_SENSOR5:
    case F_SENSOR4:  g_snprintf (buf, size, sensor_suffix[k], e->name); return buf;
    case F_CONTROL3: g_snprintf (buf, size, control_suffix[k], e->name); return buf;
    case F_CYL:      g_snprintf (buf, size, e->name, k + 1); return buf;
    case F_INJ3:     g_snprintf (buf, size, injector_suffix[k % 3], k / 3 + 1); return buf;
    case F_O2:       g_snprintf (buf, size, o2_suffix[k], e->name); return buf;
    case F_O2HEAT:   g_snprintf (buf, size, heater_suffix[k], e->name); return buf;
    case F_SOLENOID: g_snprintf (buf, size, solenoid_suffix[k], e->name); return buf;
    case F_COIL:
      g_snprintf (buf, size, k % 2 ? "Ignition coil %c primary control circuit high"
                                   : "Ignition coil %c primary control circuit low", 'A' + k / 2);
      return buf;
    }
  }
  return NULL;
}

/* a P code's group, by its third character: what the standard puts in each hundred */
static const char *
powertrain_group (int value)
{
  switch ((value >> 8) & 0x3f) {
  case 0x00: case 0x01: case 0x02: return "Fuel and air metering";
  case 0x03: return "Ignition system or misfire";
  case 0x04: return "Auxiliary emission controls";
  case 0x05: return "Vehicle speed, idle control and auxiliary inputs";
  case 0x06: return "Control module and outputs";
  case 0x07: case 0x08: case 0x09: return "Transmission";
  case 0x0a: case 0x0b: case 0x0c: return "Hybrid or electric propulsion";
  case 0x20: case 0x21: case 0x22: return "Fuel and air metering";
  case 0x23: return "Ignition system or misfire";
  case 0x24: case 0x25: return "Auxiliary emission controls";
  case 0x26: return "Control module and outputs";
  case 0x27: return "Transmission";
  case 0x2a: return "Fuel and air metering";
  case 0x34: return "Cylinder deactivation";
  default:   return NULL;
  }
}

gboolean
obd_dtc_is_generic (const char *code)
{
  int value = obd_dtc_parse (code);
  int digit;

  if (value < 0)
    return FALSE;
  digit = (value >> 12) & 3;
  switch (value >> 14) {
  case 0:   /* P0, P2 and P34-P39 are the standard's; P1 and P30-P33 the manufacturers' */
    return digit == 0 || digit == 2 || (digit == 3 && ((value >> 8) & 0x0f) >= 4);
  default:  /* C0, B0, U0 (and U3) are the standard's */
    return digit == 0 || (value >> 14 == 3 && digit == 3);
  }
}

static const char *
describe (const char *code, gboolean *known)
{
  static char buf[160];
  int value = obd_dtc_parse (code);
  const char *s = NULL;

  *known = FALSE;
  if (value < 0)
    return "Not a trouble code";
  switch (value >> 14) {
  case 0: s = lookup (powertrain, G_N_ELEMENTS (powertrain), value & 0x3fff, buf, sizeof buf); break;
  case 1: s = lookup (chassis, G_N_ELEMENTS (chassis), value & 0x3fff, buf, sizeof buf); break;
  case 3: s = lookup (network, G_N_ELEMENTS (network), value & 0x3fff, buf, sizeof buf); break;
  }
  if (s) {
    *known = TRUE;
    return s;
  }
  if (!obd_dtc_is_generic (code))
    switch (value >> 14) {
    case 0:  return "Manufacturer-specific powertrain code";
    case 1:  return "Manufacturer-specific chassis code";
    case 2:  return "Manufacturer-specific body code";
    default: return "Manufacturer-specific network code";
    }
  switch (value >> 14) {
  case 0:  return (s = powertrain_group (value & 0x3fff)) ? s : "Powertrain";
  case 1:  return "Chassis";
  case 2:  return "Body";
  default: return "Network communication";
  }
}

const char *
obd_dtc_description (const char *code)
{
  gboolean known;
  return describe (code, &known);
}

gboolean
obd_dtc_is_known (const char *code)
{
  gboolean known;
  describe (code, &known);
  return known;
}

const char *
obd_dtc_system_name (char system)
{
  switch (system) {
  case 'P': return _("Powertrain");
  case 'C': return _("Chassis");
  case 'B': return _("Body");
  case 'U': return _("Network");
  default:  return "";
  }
}

char **
obd_dtc_list_parse (const guint8 *d, int n, gboolean counted)
{
  GPtrArray *codes = g_ptr_array_new ();
  int i = 0, count = -1;

  if (counted && n > 0) {
    count = d[0];
    i = 1;
  }
  for (int pairs = 0; i + 1 < n && (count < 0 || pairs < count); i += 2, pairs++) {
    char code[6];
    if (obd_dtc_format (d[i], d[i + 1], code)) {
      gboolean dup = FALSE;
      for (guint j = 0; j < codes->len && !dup; j++)
        dup = !strcmp (codes->pdata[j], code);
      if (!dup)
        g_ptr_array_add (codes, g_strdup (code));
    }
  }
  g_ptr_array_add (codes, NULL);
  return (char **) g_ptr_array_free (codes, FALSE);
}
