/* The sensors (obd-pid.h) */
#include "obd-pid.h"

#include <glib/gi18n.h>
#include <math.h>
#include <string.h>

#define ID1(pid, sub) OBD_SENSOR_ID (0x01, pid, sub)
#define IDA(n)        OBD_SENSOR_ID (OBD_MODE_APP, n, 0)

/* a linear value: `len` bytes at `at`, times `mul` plus `add` */
#define LIN(pid, sub, name, sh, tag, q, lo, hi, dig, bytes, at, len, mul, add) \
  { ID1 (pid, sub), name, sh, tag, q, lo, hi, dig, bytes, at, len, 0, FALSE, mul, add, NULL, NULL }
/* the same, signed */
#define SLIN(pid, sub, name, sh, tag, q, lo, hi, dig, bytes, at, len, mul, add) \
  { ID1 (pid, sub), name, sh, tag, q, lo, hi, dig, bytes, at, len, 0, TRUE, mul, add, NULL, NULL }
/* the same, there only when bit `need` of byte 0 is set */
#define NLIN(pid, sub, name, sh, tag, q, lo, hi, dig, bytes, need, at, len, mul, add) \
  { ID1 (pid, sub), name, sh, tag, q, lo, hi, dig, bytes, at, len, need, FALSE, mul, add, NULL, NULL }
#define DEC(pid, sub, name, sh, q, lo, hi, dig, bytes, fn) \
  { ID1 (pid, sub), name, sh, NULL, q, lo, hi, dig, bytes, 0, 0, 0, FALSE, 0, 0, fn, NULL }
#define TXT(pid, name, sh, bytes, fn) \
  { ID1 (pid, 0), name, sh, NULL, OBD_Q_TEXT, 0, 0, 0, bytes, 0, 0, 0, FALSE, 0, 0, NULL, fn }
#define APP(n, name, sh, q, lo, hi, dig) \
  { IDA (n), name, sh, NULL, q, lo, hi, dig, 0, 0, 0, 0, FALSE, 0, 0, NULL, NULL }

#define PCT (100.0 / 255)
#define TRIM (100.0 / 128)
#define LAMBDA (2.0 / 65536)

static char *text_monitors (const ObdSensor *s, const guint8 *d, int n);
static char *text_fuel_system (const ObdSensor *s, const guint8 *d, int n);
static char *text_secondary_air (const ObdSensor *s, const guint8 *d, int n);
static char *text_o2_present (const ObdSensor *s, const guint8 *d, int n);
static char *text_obd_standard (const ObdSensor *s, const guint8 *d, int n);
static char *text_pto (const ObdSensor *s, const guint8 *d, int n);
static char *text_fuel_type (const ObdSensor *s, const guint8 *d, int n);
static double decode_gear (const ObdSensor *s, const guint8 *d, int n);
static double decode_run_time (const ObdSensor *s, const guint8 *d, int n);
static double decode_odometer (const ObdSensor *s, const guint8 *d, int n);
static double decode_egt (const ObdSensor *s, const guint8 *d, int n);

static const ObdSensor sensors[] = {
  TXT (0x01, N_("Monitor status since codes were cleared"), N_("Monitors"), 4, text_monitors),
  TXT (0x03, N_("Fuel system status"), N_("Fuel system"), 2, text_fuel_system),
  LIN (0x04, 0, N_("Calculated engine load"), N_("Calc. load"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x05, 0, N_("Engine coolant temperature"), N_("Coolant temp."), NULL, OBD_Q_TEMPERATURE, -40, 140, 0, 1, 0, 1,
       1, -40),
  LIN (0x06, 0, N_("Short term fuel trim, %s"), N_("STFT %s"), N_("bank 1"), OBD_Q_PERCENT, -30, 30, 1, 0, 0, 1, TRIM,
       -100),
  LIN (0x07, 0, N_("Long term fuel trim, %s"), N_("LTFT %s"), N_("bank 1"), OBD_Q_PERCENT, -30, 30, 1, 0, 0, 1, TRIM,
       -100),
  LIN (0x08, 0, N_("Short term fuel trim, %s"), N_("STFT %s"), N_("bank 2"), OBD_Q_PERCENT, -30, 30, 1, 0, 0, 1, TRIM,
       -100),
  LIN (0x09, 0, N_("Long term fuel trim, %s"), N_("LTFT %s"), N_("bank 2"), OBD_Q_PERCENT, -30, 30, 1, 0, 0, 1, TRIM,
       -100),
  LIN (0x0a, 0, N_("Fuel pressure"), N_("Fuel pressure"), NULL, OBD_Q_PRESSURE, 0, 765, 0, 1, 0, 1, 3, 0),
  LIN (0x0b, 0, N_("Intake manifold absolute pressure"), N_("Intake pressure"), NULL, OBD_Q_PRESSURE, 0, 255, 0, 1, 0,
       1, 1, 0),
  LIN (0x0c, 0, N_("Engine speed"), N_("Engine RPM"), NULL, OBD_Q_RPM, 0, 8000, 0, 2, 0, 2, 0.25, 0),
  LIN (0x0d, 0, N_("Vehicle speed"), N_("Speed"), NULL, OBD_Q_SPEED, 0, 240, 0, 1, 0, 1, 1, 0),
  LIN (0x0e, 0, N_("Timing advance"), N_("Timing adv."), NULL, OBD_Q_DEGREES, -64, 64, 1, 1, 0, 1, 0.5, -64),
  LIN (0x0f, 0, N_("Intake air temperature"), N_("Intake air temp."), NULL, OBD_Q_TEMPERATURE, -40, 120, 0, 1, 0, 1,
       1, -40),
  LIN (0x10, 0, N_("Mass air flow rate"), N_("MAF"), NULL, OBD_Q_FLOW, 0, 300, 2, 2, 0, 2, 0.01, 0),
  LIN (0x11, 0, N_("Throttle position"), N_("Throttle"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  TXT (0x12, N_("Commanded secondary air status"), N_("Secondary air"), 1, text_secondary_air),
  TXT (0x13, N_("Oxygen sensors present"), N_("O2 sensors"), 1, text_o2_present),
  LIN (0x14, 0, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "B1S1", OBD_Q_VOLTAGE, 0, 1.275, 3, 2, 0, 1, 0.005, 0),
  LIN (0x14, 1, N_("Oxygen sensor %s fuel trim"), N_("O2 trim %s"), "B1S1", OBD_Q_PERCENT, -100, 100, 1, 2, 1, 1, TRIM,
       -100),
  LIN (0x15, 0, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "B1S2", OBD_Q_VOLTAGE, 0, 1.275, 3, 2, 0, 1, 0.005, 0),
  LIN (0x15, 1, N_("Oxygen sensor %s fuel trim"), N_("O2 trim %s"), "B1S2", OBD_Q_PERCENT, -100, 100, 1, 2, 1, 1, TRIM,
       -100),
  LIN (0x16, 0, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "B1S3", OBD_Q_VOLTAGE, 0, 1.275, 3, 2, 0, 1, 0.005, 0),
  LIN (0x17, 0, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "B1S4", OBD_Q_VOLTAGE, 0, 1.275, 3, 2, 0, 1, 0.005, 0),
  LIN (0x18, 0, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "B2S1", OBD_Q_VOLTAGE, 0, 1.275, 3, 2, 0, 1, 0.005, 0),
  LIN (0x18, 1, N_("Oxygen sensor %s fuel trim"), N_("O2 trim %s"), "B2S1", OBD_Q_PERCENT, -100, 100, 1, 2, 1, 1, TRIM,
       -100),
  LIN (0x19, 0, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "B2S2", OBD_Q_VOLTAGE, 0, 1.275, 3, 2, 0, 1, 0.005, 0),
  LIN (0x1a, 0, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "B2S3", OBD_Q_VOLTAGE, 0, 1.275, 3, 2, 0, 1, 0.005, 0),
  LIN (0x1b, 0, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "B2S4", OBD_Q_VOLTAGE, 0, 1.275, 3, 2, 0, 1, 0.005, 0),
  TXT (0x1c, N_("OBD standard the vehicle conforms to"), N_("OBD standard"), 1, text_obd_standard),
  TXT (0x1d, N_("Oxygen sensors present"), N_("O2 sensors"), 1, text_o2_present),
  TXT (0x1e, N_("Auxiliary input status"), N_("PTO"), 1, text_pto),
  LIN (0x1f, 0, N_("Run time since engine start"), N_("Run time"), NULL, OBD_Q_SECONDS, 0, 3600, 0, 2, 0, 2, 1, 0),
  LIN (0x21, 0, N_("Distance traveled with the check engine light on"), N_("Dist. with MIL"), NULL, OBD_Q_DISTANCE, 0,
       1000, 0, 2, 0, 2, 1, 0),
  LIN (0x22, 0, N_("Fuel rail pressure (relative to manifold vacuum)"), N_("Fuel rail press."), NULL, OBD_Q_PRESSURE,
       0, 5177, 1, 2, 0, 2, 0.079, 0),
  LIN (0x23, 0, N_("Fuel rail gauge pressure"), N_("Fuel rail press."), NULL, OBD_Q_PRESSURE, 0, 200000, 0, 2, 0, 2,
       10, 0),
  LIN (0x24, 0, N_("Oxygen sensor %s equivalence ratio"), N_("Lambda %s"), "1", OBD_Q_RATIO, 0, 2, 3, 4, 0, 2, LAMBDA,
       0),
  LIN (0x24, 1, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "1", OBD_Q_VOLTAGE, 0, 8, 3, 4, 2, 2, 8.0 / 65536, 0),
  LIN (0x25, 0, N_("Oxygen sensor %s equivalence ratio"), N_("Lambda %s"), "2", OBD_Q_RATIO, 0, 2, 3, 4, 0, 2, LAMBDA,
       0),
  LIN (0x25, 1, N_("Oxygen sensor %s voltage"), N_("O2 %s"), "2", OBD_Q_VOLTAGE, 0, 8, 3, 4, 2, 2, 8.0 / 65536, 0),
  LIN (0x2c, 0, N_("Commanded EGR"), N_("Cmd. EGR"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x2d, 0, N_("EGR error"), N_("EGR error"), NULL, OBD_Q_PERCENT, -100, 100, 1, 1, 0, 1, TRIM, -100),
  LIN (0x2e, 0, N_("Commanded evaporative purge"), N_("Cmd. purge"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x2f, 0, N_("Fuel tank level"), N_("Fuel level"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x30, 0, N_("Warm-ups since codes were cleared"), N_("Warm-ups"), NULL, OBD_Q_NONE, 0, 255, 0, 1, 0, 1, 1, 0),
  LIN (0x31, 0, N_("Distance traveled since codes were cleared"), N_("Dist. since clear"), NULL, OBD_Q_DISTANCE, 0,
       65535, 0, 2, 0, 2, 1, 0),
  SLIN (0x32, 0, N_("Evaporative system vapor pressure"), N_("Evap pressure"), NULL, OBD_Q_PRESSURE, -8.192, 8.192, 3,
        2, 0, 2, 0.25 / 1000, 0),
  LIN (0x33, 0, N_("Absolute barometric pressure"), N_("Baro pressure"), NULL, OBD_Q_PRESSURE, 0, 255, 0, 1, 0, 1, 1,
       0),
  LIN (0x34, 0, N_("Oxygen sensor %s equivalence ratio"), N_("Lambda %s"), "1", OBD_Q_RATIO, 0, 2, 3, 4, 0, 2, LAMBDA,
       0),
  LIN (0x34, 1, N_("Oxygen sensor %s current"), N_("O2 current %s"), "1", OBD_Q_CURRENT, -128, 128, 2, 4, 2, 2,
       1.0 / 256, -128),
  LIN (0x35, 0, N_("Oxygen sensor %s equivalence ratio"), N_("Lambda %s"), "2", OBD_Q_RATIO, 0, 2, 3, 4, 0, 2, LAMBDA,
       0),
  LIN (0x35, 1, N_("Oxygen sensor %s current"), N_("O2 current %s"), "2", OBD_Q_CURRENT, -128, 128, 2, 4, 2, 2,
       1.0 / 256, -128),
  LIN (0x3c, 0, N_("Catalyst temperature %s"), N_("Cat. temp. %s"), "B1S1", OBD_Q_TEMPERATURE, -40, 1000, 0, 2, 0, 2,
       0.1, -40),
  LIN (0x3d, 0, N_("Catalyst temperature %s"), N_("Cat. temp. %s"), "B2S1", OBD_Q_TEMPERATURE, -40, 1000, 0, 2, 0, 2,
       0.1, -40),
  LIN (0x3e, 0, N_("Catalyst temperature %s"), N_("Cat. temp. %s"), "B1S2", OBD_Q_TEMPERATURE, -40, 1000, 0, 2, 0, 2,
       0.1, -40),
  LIN (0x3f, 0, N_("Catalyst temperature %s"), N_("Cat. temp. %s"), "B2S2", OBD_Q_TEMPERATURE, -40, 1000, 0, 2, 0, 2,
       0.1, -40),
  TXT (0x41, N_("Monitor status this drive cycle"), N_("Monitors (cycle)"), 4, text_monitors),
  LIN (0x42, 0, N_("Control module voltage"), N_("Module voltage"), NULL, OBD_Q_VOLTAGE, 0, 16, 2, 2, 0, 2, 0.001, 0),
  LIN (0x43, 0, N_("Absolute load value"), N_("Abs. load"), NULL, OBD_Q_PERCENT, 0, 100, 1, 2, 0, 2, PCT, 0),
  LIN (0x44, 0, N_("Commanded air-fuel equivalence ratio"), N_("Cmd. lambda"), NULL, OBD_Q_RATIO, 0, 2, 3, 2, 0, 2,
       LAMBDA, 0),
  LIN (0x45, 0, N_("Relative throttle position"), N_("Rel. throttle"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT,
       0),
  LIN (0x46, 0, N_("Ambient air temperature"), N_("Ambient temp."), NULL, OBD_Q_TEMPERATURE, -40, 60, 0, 1, 0, 1, 1,
       -40),
  LIN (0x47, 0, N_("Absolute throttle position %s"), N_("Throttle %s"), "B", OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x48, 0, N_("Absolute throttle position %s"), N_("Throttle %s"), "C", OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x49, 0, N_("Accelerator pedal position %s"), N_("Pedal %s"), "D", OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x4a, 0, N_("Accelerator pedal position %s"), N_("Pedal %s"), "E", OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x4b, 0, N_("Accelerator pedal position %s"), N_("Pedal %s"), "F", OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x4c, 0, N_("Commanded throttle actuator"), N_("Cmd. throttle"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT,
       0),
  LIN (0x4d, 0, N_("Time run with the check engine light on"), N_("Time with MIL"), NULL, OBD_Q_MINUTES, 0, 65535, 0,
       2, 0, 2, 1, 0),
  LIN (0x4e, 0, N_("Time since codes were cleared"), N_("Time since clear"), NULL, OBD_Q_MINUTES, 0, 65535, 0, 2, 0, 2,
       1, 0),
  TXT (0x51, N_("Fuel type"), N_("Fuel type"), 1, text_fuel_type),
  LIN (0x52, 0, N_("Ethanol fuel percentage"), N_("Ethanol"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1, PCT, 0),
  LIN (0x53, 0, N_("Absolute evaporative system vapor pressure"), N_("Abs. evap press."), NULL, OBD_Q_PRESSURE, 0,
       327.675, 2, 2, 0, 2, 0.005, 0),
  SLIN (0x54, 0, N_("Evaporative system vapor pressure"), N_("Evap pressure"), NULL, OBD_Q_PRESSURE, -32.768, 32.767,
        3, 2, 0, 2, 0.001, 0),
  LIN (0x55, 0, N_("Short term secondary oxygen sensor trim, %s"), N_("STSOT %s"), N_("bank 1"), OBD_Q_PERCENT, -100,
       100, 1, 0, 0, 1, TRIM, -100),
  LIN (0x56, 0, N_("Long term secondary oxygen sensor trim, %s"), N_("LTSOT %s"), N_("bank 1"), OBD_Q_PERCENT, -100,
       100, 1, 0, 0, 1, TRIM, -100),
  LIN (0x59, 0, N_("Fuel rail absolute pressure"), N_("Fuel rail press."), NULL, OBD_Q_PRESSURE, 0, 655350, 0, 2, 0,
       2, 10, 0),
  LIN (0x5a, 0, N_("Relative accelerator pedal position"), N_("Rel. pedal"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0, 1,
       PCT, 0),
  LIN (0x5b, 0, N_("Hybrid battery pack remaining life"), N_("Hybrid battery"), NULL, OBD_Q_PERCENT, 0, 100, 1, 1, 0,
       1, PCT, 0),
  LIN (0x5c, 0, N_("Engine oil temperature"), N_("Oil temp."), NULL, OBD_Q_TEMPERATURE, -40, 160, 0, 1, 0, 1, 1, -40),
  LIN (0x5d, 0, N_("Fuel injection timing"), N_("Injection timing"), NULL, OBD_Q_DEGREES, -210, 302, 2, 2, 0, 2,
       1.0 / 128, -210),
  LIN (0x5e, 0, N_("Engine fuel rate"), N_("Fuel rate"), NULL, OBD_Q_FUEL_RATE, 0, 100, 2, 2, 0, 2, 0.05, 0),
  LIN (0x61, 0, N_("Driver's demand engine torque"), N_("Demand torque"), NULL, OBD_Q_PERCENT, -125, 130, 0, 1, 0, 1,
       1, -125),
  LIN (0x62, 0, N_("Actual engine torque"), N_("Actual torque"), NULL, OBD_Q_PERCENT, -125, 130, 0, 1, 0, 1, 1, -125),
  LIN (0x63, 0, N_("Engine reference torque"), N_("Ref. torque"), NULL, OBD_Q_TORQUE, 0, 1000, 0, 2, 0, 2, 1, 0),
  LIN (0x64, 0, N_("Engine torque at idle"), N_("Idle torque"), NULL, OBD_Q_PERCENT, -125, 130, 0, 5, 0, 1, 1, -125),
  NLIN (0x66, 0, N_("Mass air flow sensor %s"), N_("MAF %s"), "A", OBD_Q_FLOW, 0, 300, 2, 5, 0x01, 1, 2, 1.0 / 32, 0),
  NLIN (0x67, 0, N_("Engine coolant temperature %s"), N_("Coolant temp. %s"), "1", OBD_Q_TEMPERATURE, -40, 140, 0, 3,
        0x01, 1, 1, 1, -40),
  NLIN (0x67, 1, N_("Engine coolant temperature %s"), N_("Coolant temp. %s"), "2", OBD_Q_TEMPERATURE, -40, 140, 0, 3,
        0x02, 2, 1, 1, -40),
  NLIN (0x68, 0, N_("Intake air temperature %s"), N_("Intake air temp. %s"), "1", OBD_Q_TEMPERATURE, -40, 120, 0, 0,
        0x01, 1, 1, 1, -40),
  NLIN (0x68, 1, N_("Intake air temperature %s"), N_("Intake air temp. %s"), "2", OBD_Q_TEMPERATURE, -40, 120, 0, 0,
        0x02, 2, 1, 1, -40),
  NLIN (0x70, 0, N_("Commanded boost pressure %s"), N_("Cmd. boost %s"), "A", OBD_Q_PRESSURE, 0, 300, 1, 10, 0x01, 1,
        2, 0.03125, 0),
  NLIN (0x70, 1, N_("Boost pressure %s"), N_("Boost %s"), "A", OBD_Q_PRESSURE, 0, 300, 1, 10, 0x02, 3, 2, 0.03125, 0),
  NLIN (0x73, 0, N_("Exhaust pressure %s"), N_("Exhaust press. %s"), N_("bank 1"), OBD_Q_PRESSURE, 0, 655, 2, 5, 0x01,
        1, 2, 0.01, 0),
  NLIN (0x74, 0, N_("Turbocharger speed %s"), N_("Turbo RPM %s"), "A", OBD_Q_RPM, 0, 300000, 0, 5, 0x01, 1, 2, 10, 0),
  DEC (0x78, 0, N_("Exhaust gas temperature, bank 1 sensor 1"), N_("EGT B1S1"), OBD_Q_TEMPERATURE, -40, 1100, 0, 9,
       decode_egt),
  DEC (0x78, 1, N_("Exhaust gas temperature, bank 1 sensor 2"), N_("EGT B1S2"), OBD_Q_TEMPERATURE, -40, 1100, 0, 9,
       decode_egt),
  NLIN (0x7c, 0, N_("Diesel particulate filter temperature"), N_("DPF temp."), NULL, OBD_Q_TEMPERATURE, -40, 1100, 0,
        9, 0x01, 1, 2, 0.1, -40),
  DEC (0x7f, 0, N_("Total engine run time"), N_("Engine run time"), OBD_Q_SECONDS, 0, 1e7, 0, 13, decode_run_time),
  LIN (0x8e, 0, N_("Engine friction torque"), N_("Friction torque"), NULL, OBD_Q_PERCENT, -125, 130, 0, 1, 0, 1, 1,
       -125),
  LIN (0x9e, 0, N_("Engine exhaust flow rate"), N_("Exhaust flow"), NULL, OBD_Q_FLOW, 0, 3641, 1, 2, 0, 2, 0.2 / 3.6,
       0),
  LIN (0xa2, 0, N_("Cylinder fuel rate"), N_("Cyl. fuel rate"), NULL, OBD_Q_MG_STROKE, 0, 2048, 1, 2, 0, 2, 1.0 / 32,
       0),
  DEC (0xa4, 0, N_("Transmission gear"), N_("Gear"), OBD_Q_NONE, 0, 10, 0, 4, decode_gear),
  DEC (0xa6, 0, N_("Odometer"), N_("Odometer"), OBD_Q_DISTANCE, 0, 1e6, 1, 4, decode_odometer),

  /* the app's own */
  APP (OBD_APP_VOLTAGE, N_("Adapter voltage"), N_("Voltage"), OBD_Q_VOLTAGE, 9, 16, 1),
  APP (OBD_APP_FUEL_RATE, N_("Instant fuel rate"), N_("Inst. fuel rate"), OBD_Q_FUEL_RATE, 0, 30, 2),
  APP (OBD_APP_CONSUMPTION, N_("Instant fuel consumption"), N_("Inst. fuel cons."), OBD_Q_CONSUMPTION, 0, 30, 1),
  APP (OBD_APP_AVG_CONSUMPTION, N_("Average fuel consumption"), N_("Avg. fuel cons."), OBD_Q_CONSUMPTION, 0, 30, 1),
  APP (OBD_APP_DISTANCE, N_("Distance traveled"), N_("Distance"), OBD_Q_DISTANCE, 0, 1000, 2),
  APP (OBD_APP_FUEL_USED, N_("Fuel used"), N_("Fuel used"), OBD_Q_VOLUME, 0, 100, 2),
  APP (OBD_APP_TRIP_TIME, N_("Trip time"), N_("Trip time"), OBD_Q_SECONDS, 0, 36000, 0),
  APP (OBD_APP_AVG_SPEED, N_("Average speed"), N_("Avg. speed"), OBD_Q_SPEED, 0, 200, 1),
  APP (OBD_APP_FUEL_COST, N_("Fuel cost"), N_("Fuel cost"), OBD_Q_MONEY, 0, 100, 2),
  APP (OBD_APP_ACCELERATION, N_("Acceleration"), N_("Acceleration"), OBD_Q_ACCELERATION, -10, 10, 2),
  APP (OBD_APP_POWER, N_("Engine power"), N_("Power"), OBD_Q_POWER, 0, 300, 0),
};

const ObdSensor *
obd_sensors (guint *n)
{
  *n = G_N_ELEMENTS (sensors);
  return sensors;
}

const ObdSensor *
obd_sensor_find (guint32 id)
{
  for (guint i = 0; i < G_N_ELEMENTS (sensors); i++)
    if (sensors[i].id == id)
      return &sensors[i];
  return NULL;
}

int
obd_sensors_for_pid (guint8 pid, const ObdSensor **out, int max)
{
  int n = 0;

  for (guint i = 0; i < G_N_ELEMENTS (sensors) && n < max; i++)
    if (OBD_SENSOR_MODE (sensors[i].id) == 0x01 && OBD_SENSOR_PID (sensors[i].id) == pid)
      out[n++] = &sensors[i];
  return n;
}

/* every PID's length in service 01, from the standard's table; 0 where it varies or is not known */
int
obd_pid_length (guint8 pid)
{
  static const guint8 lengths[0xc1] = {
    [0x00] = 4, [0x01] = 4, [0x02] = 2, [0x03] = 2, [0x04] = 1, [0x05] = 1, [0x0a] = 1, [0x0b] = 1, [0x0c] = 2,
    [0x0d] = 1, [0x0e] = 1, [0x0f] = 1, [0x10] = 2, [0x11] = 1, [0x12] = 1, [0x13] = 1,
    [0x14] = 2, [0x15] = 2, [0x16] = 2, [0x17] = 2, [0x18] = 2, [0x19] = 2, [0x1a] = 2, [0x1b] = 2,
    [0x1c] = 1, [0x1d] = 1, [0x1e] = 1, [0x1f] = 2, [0x20] = 4, [0x21] = 2, [0x22] = 2, [0x23] = 2,
    [0x24] = 4, [0x25] = 4, [0x26] = 4, [0x27] = 4, [0x28] = 4, [0x29] = 4, [0x2a] = 4, [0x2b] = 4,
    [0x2c] = 1, [0x2d] = 1, [0x2e] = 1, [0x2f] = 1, [0x30] = 1, [0x31] = 2, [0x32] = 2, [0x33] = 1,
    [0x34] = 4, [0x35] = 4, [0x36] = 4, [0x37] = 4, [0x38] = 4, [0x39] = 4, [0x3a] = 4, [0x3b] = 4,
    [0x3c] = 2, [0x3d] = 2, [0x3e] = 2, [0x3f] = 2, [0x40] = 4, [0x41] = 4, [0x42] = 2, [0x43] = 2,
    [0x44] = 2, [0x45] = 1, [0x46] = 1, [0x47] = 1, [0x48] = 1, [0x49] = 1, [0x4a] = 1, [0x4b] = 1,
    [0x4c] = 1, [0x4d] = 2, [0x4e] = 2, [0x4f] = 4, [0x50] = 4, [0x51] = 1, [0x52] = 1, [0x53] = 2,
    [0x54] = 2, [0x59] = 2, [0x5a] = 1, [0x5b] = 1, [0x5c] = 1, [0x5d] = 2, [0x5e] = 2, [0x5f] = 1,
    [0x60] = 4, [0x61] = 1, [0x62] = 1, [0x63] = 2, [0x64] = 5, [0x65] = 2, [0x66] = 5, [0x67] = 3,
    [0x6f] = 3, [0x70] = 10, [0x71] = 6, [0x72] = 5, [0x73] = 5, [0x74] = 5, [0x77] = 5,
    [0x78] = 9, [0x79] = 9, [0x7a] = 7, [0x7b] = 7, [0x7c] = 9, [0x7d] = 1, [0x7e] = 1, [0x7f] = 13,
    [0x80] = 4, [0x84] = 1, [0x8d] = 1, [0x8e] = 1, [0x92] = 2, [0x9e] = 2, [0xa0] = 4, [0xa2] = 2,
    [0xa4] = 4, [0xa5] = 4, [0xa6] = 4, [0xc0] = 4,
  };

  return pid < G_N_ELEMENTS (lengths) ? lengths[pid] : 0;
}

gboolean
obd_pid_is_support (guint8 pid)
{
  return pid % 0x20 == 0;
}

void
obd_support_bits (guint8 base, const guint8 *d, int n, guint8 set[32])
{
  for (int i = 0; i < 32 && i / 8 < n; i++)
    if (d[i / 8] & (0x80 >> (i % 8)) && base + i + 1 < 256)
      OBD_SET_ADD (set, base + i + 1);
}

double
obd_sensor_decode (const ObdSensor *s, const guint8 *d, int n)
{
  if (s->decode)
    return s->decode (s, d, n);
  if (s->quantity == OBD_Q_TEXT || s->len == 0 || s->at + s->len > n)
    return NAN;
  if (s->need && !(d[0] & s->need))
    return NAN;
  /* an oxygen sensor's trim byte 0xff: the sensor is not used for trim */
  if (s->quantity == OBD_Q_PERCENT && s->len == 1 && s->mul == TRIM && OBD_SENSOR_PID (s->id) >= 0x14
      && OBD_SENSOR_PID (s->id) <= 0x1b && d[s->at] == 0xff)
    return NAN;
  guint32 raw = 0;
  for (int i = 0; i < s->len; i++)
    raw = raw << 8 | d[s->at + i];
  double v = raw;
  if (s->sign && s->len == 2)
    v = (gint16) raw;
  else if (s->sign && s->len == 1)
    v = (gint8) raw;
  return v * s->mul + s->add;
}

char *
obd_sensor_text (const ObdSensor *s, const guint8 *d, int n)
{
  if (s->text)
    return s->text (s, d, n);
  return NULL;
}

static GHashTable *names;

static const char *
formatted (const ObdSensor *s, const char *format, gboolean shrt)
{
  if (!s->tag)
    return _(format);
  if (!names)
    names = g_hash_table_new_full (g_direct_hash, g_direct_equal, NULL, g_free);
  gpointer key = GUINT_TO_POINTER (s->id << 1 | shrt);
  char *done = g_hash_table_lookup (names, key);
  if (!done) {
    /* a tag in words ("bank 1") is translated, one in letters and digits ("B1S1") is not */
    const char *tag = g_ascii_isalnum (s->tag[0]) && !strchr (s->tag, ' ') ? s->tag : _(s->tag);
    done = g_strdup_printf (_(format), tag);
    g_hash_table_insert (names, key, done);
  }
  return done;
}

const char *
obd_sensor_name (const ObdSensor *s)
{
  return formatted (s, s->name, FALSE);
}

const char *
obd_sensor_short_name (const ObdSensor *s)
{
  return formatted (s, s->short_name, TRUE);
}

/* ---- the decoders of their own ---- */

static double
decode_gear (const ObdSensor *s, const guint8 *d, int n)
{
  if (n < 2 || !(d[0] & 0x02))
    return NAN;
  return d[1] >> 4;
}

static double
decode_run_time (const ObdSensor *s, const guint8 *d, int n)
{
  if (n < 5 || !(d[0] & 0x01))
    return NAN;
  return (double) ((guint32) d[1] << 24 | (guint32) d[2] << 16 | (guint32) d[3] << 8 | d[4]);
}

static double
decode_odometer (const ObdSensor *s, const guint8 *d, int n)
{
  if (n < 4)
    return NAN;
  return ((guint32) d[0] << 24 | (guint32) d[1] << 16 | (guint32) d[2] << 8 | d[3]) / 10.0;
}

/* PID 78: byte 0 says which of the four sensors are there, then each two bytes */
static double
decode_egt (const ObdSensor *s, const guint8 *d, int n)
{
  int k = OBD_SENSOR_SUB (s->id);
  if (n < 3 + 2 * k || !(d[0] & (1 << k)))
    return NAN;
  return (d[1 + 2 * k] << 8 | d[2 + 2 * k]) / 10.0 - 40;
}

/* ---- the statuses in words ---- */

static char *
text_fuel_system (const ObdSensor *s, const guint8 *d, int n)
{
  static const char *const states[] = {
    N_("Open loop, engine not warm yet"),
    N_("Closed loop, oxygen sensors in use"),
    N_("Open loop, load or deceleration"),
    N_("Open loop, system fault"),
    N_("Closed loop, a sensor fault"),
  };

  if (n < 1)
    return NULL;
  for (guint i = 0; i < G_N_ELEMENTS (states); i++)
    if (d[0] == 1u << i)
      return g_strdup (_(states[i]));
  return g_strdup (d[0] == 0 ? _("Not reported") : _("Unknown"));
}

static char *
text_secondary_air (const ObdSensor *s, const guint8 *d, int n)
{
  static const char *const states[] = {
    N_("Upstream"),
    N_("Downstream of the catalytic converter"),
    N_("From the outside or off"),
    N_("Pump on for diagnostics"),
  };

  if (n < 1)
    return NULL;
  for (guint i = 0; i < G_N_ELEMENTS (states); i++)
    if (d[0] == 1u << i)
      return g_strdup (_(states[i]));
  return g_strdup (_("Unknown"));
}

static char *
text_o2_present (const ObdSensor *s, const guint8 *d, int n)
{
  GString *str = g_string_new (NULL);
  gboolean four_banks = OBD_SENSOR_PID (s->id) == 0x1d;

  if (n < 1)
    return NULL;
  for (int i = 0; i < 8; i++)
    if (d[0] & (1 << i)) {
      int bank = four_banks ? i / 2 + 1 : i / 4 + 1, sensor = four_banks ? i % 2 + 1 : i % 4 + 1;
      g_string_append_printf (str, "%sB%dS%d", str->len ? ", " : "", bank, sensor);
    }
  if (!str->len)
    g_string_append (str, _("None"));
  return g_string_free (str, FALSE);
}

static char *
text_obd_standard (const ObdSensor *s, const guint8 *d, int n)
{
  static const char *const standards[] = {
    [1] = "OBD-II (CARB)", [2] = "OBD (EPA)", [3] = "OBD + OBD-II", [4] = "OBD-I", [6] = "EOBD",
    [7] = "EOBD + OBD-II", [8] = "EOBD + OBD", [9] = "EOBD + OBD + OBD-II", [10] = "JOBD", [11] = "JOBD + OBD-II",
    [12] = "JOBD + EOBD", [13] = "JOBD + EOBD + OBD-II", [17] = "EMD", [18] = "EMD+", [19] = "HD OBD-C",
    [20] = "HD OBD", [21] = "WWH OBD", [23] = "HD EOBD-I", [24] = "HD EOBD-I N", [25] = "HD EOBD-II",
    [26] = "HD EOBD-II N", [28] = "OBDBr-1", [29] = "OBDBr-2", [30] = "KOBD", [31] = "IOBD I", [32] = "IOBD II",
    [33] = "HD EOBD-VI",
  };

  if (n < 1)
    return NULL;
  if (d[0] < G_N_ELEMENTS (standards) && standards[d[0]])
    return g_strdup (standards[d[0]]);
  if (d[0] == 5)
    return g_strdup (_("Not OBD compliant"));
  return g_strdup_printf ("%u", d[0]);
}

static char *
text_pto (const ObdSensor *s, const guint8 *d, int n)
{
  if (n < 1)
    return NULL;
  return g_strdup (d[0] & 1 ? _("Power take-off active") : _("Power take-off inactive"));
}

static char *
text_fuel_type (const ObdSensor *s, const guint8 *d, int n)
{
  static const char *const types[] = {
    N_("Not available"), N_("Gasoline"), N_("Methanol"), N_("Ethanol"), N_("Diesel"), N_("Propane"),
    N_("Natural gas"), N_("Propane"), N_("Electric"), N_("Bifuel, gasoline"), N_("Bifuel, methanol"),
    N_("Bifuel, ethanol"), N_("Bifuel, propane"), N_("Bifuel, natural gas"), N_("Bifuel, natural gas"),
    N_("Bifuel, electric"), N_("Bifuel, electric and combustion"), N_("Hybrid, gasoline"), N_("Hybrid, ethanol"),
    N_("Hybrid, diesel"), N_("Hybrid, electric"), N_("Hybrid, electric and combustion"), N_("Hybrid, regenerative"),
    N_("Bifuel, diesel"),
  };

  if (n < 1)
    return NULL;
  return g_strdup (d[0] < G_N_ELEMENTS (types) ? _(types[d[0]]) : _("Unknown"));
}

/* ---- the monitors ---- */

static const char *const common_monitors[] = { N_("Misfire"), N_("Fuel system"), N_("Components") };
static const char *const spark_monitors[] = {
  N_("Catalyst"), N_("Heated catalyst"), N_("Evaporative system"), N_("Secondary air system"),
  N_("A/C refrigerant"), N_("Oxygen sensor"), N_("Oxygen sensor heater"), N_("EGR and VVT system"),
};
static const char *const compression_monitors[] = {
  N_("NMHC catalyst"), N_("NOx and SCR aftertreatment"), NULL, N_("Boost pressure"), NULL,
  N_("Exhaust gas sensor"), N_("Particulate filter"), N_("EGR and VVT system"),
};

gboolean
obd_readiness_parse (const guint8 *d, int n, gboolean this_cycle, ObdReadiness *r)
{
  memset (r, 0, sizeof *r);
  if (n < 4)
    return FALSE;
  if (!this_cycle) {
    r->mil = (d[0] & 0x80) != 0;
    r->dtc_count = d[0] & 0x7f;
  }
  r->compression = (d[1] & 0x08) != 0;
  for (int i = 0; i < 3; i++) {
    ObdMonitor *m = &r->monitors[r->n_monitors++];
    m->name = common_monitors[i];
    m->state = !(d[1] & (1 << i)) ? OBD_MON_NOT_AVAILABLE : d[1] & (0x10 << i) ? OBD_MON_INCOMPLETE : OBD_MON_COMPLETE;
  }
  for (int i = 0; i < 8; i++) {
    const char *name = r->compression ? compression_monitors[i] : spark_monitors[i];
    if (!name)
      continue;
    ObdMonitor *m = &r->monitors[r->n_monitors++];
    m->name = name;
    m->state = !(d[2] & (1 << i)) ? OBD_MON_NOT_AVAILABLE : d[3] & (1 << i) ? OBD_MON_INCOMPLETE : OBD_MON_COMPLETE;
  }
  return TRUE;
}

static char *
text_monitors (const ObdSensor *s, const guint8 *d, int n)
{
  ObdReadiness r;
  GString *str;

  if (!obd_readiness_parse (d, n, OBD_SENSOR_PID (s->id) == 0x41, &r))
    return NULL;
  str = g_string_new (NULL);
  if (OBD_SENSOR_PID (s->id) == 0x01) {
    g_string_append_printf (str, "%s\n", r.mil ? _("Check engine light: on") : _("Check engine light: off"));
    g_string_append_printf (str, _("Codes stored: %d"), r.dtc_count);
    g_string_append_c (str, '\n');
  }
  for (int i = 0; i < r.n_monitors; i++) {
    const char *state = r.monitors[i].state == OBD_MON_COMPLETE ? _("complete")
                      : r.monitors[i].state == OBD_MON_INCOMPLETE ? _("not complete") : _("not available");
    /* TRANSLATORS: a monitor and its state: "Catalyst: complete" */
    g_string_append_printf (str, _("%s: %s"), _(r.monitors[i].name), state);
    if (i + 1 < r.n_monitors)
      g_string_append_c (str, '\n');
  }
  return g_string_free (str, FALSE);
}
