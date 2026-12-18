/* The units the values are shown in.
 *
 * Every value is kept in one unit per quantity, the metric one the car gives (km/h, km, °C, kPa, g/s, L, L/100 km,
 * m/s², kW, N·m, L/h); the user picks for each quantity which unit it is shown in (Settings, Units), as the original's
 * first run and its Settings do: speed and distance together, fuel consumption, volume, pressure, flow, temperature,
 * acceleration, power and torque. */
#pragma once

#include <glib.h>

G_BEGIN_DECLS

typedef enum {
  OBD_Q_NONE,           /* a number without a unit (a count, a ratio) */
  OBD_Q_SPEED,          /* km/h */
  OBD_Q_DISTANCE,       /* km */
  OBD_Q_TEMPERATURE,    /* °C */
  OBD_Q_PRESSURE,       /* kPa */
  OBD_Q_FLOW,           /* g/s, the air's mass */
  OBD_Q_VOLUME,         /* L */
  OBD_Q_CONSUMPTION,    /* L/100 km */
  OBD_Q_FUEL_RATE,      /* L/h */
  OBD_Q_ACCELERATION,   /* m/s² */
  OBD_Q_POWER,          /* kW */
  OBD_Q_TORQUE,         /* N·m */
  /* fixed units: shown as they are */
  OBD_Q_PERCENT,        /* % */
  OBD_Q_RPM,            /* rpm */
  OBD_Q_VOLTAGE,        /* V */
  OBD_Q_CURRENT,        /* mA */
  OBD_Q_SECONDS,        /* s */
  OBD_Q_MINUTES,        /* min */
  OBD_Q_DEGREES,        /* ° (an angle) */
  OBD_Q_RATIO,          /* λ, an equivalence ratio */
  OBD_Q_MG_STROKE,      /* mg/stroke */
  OBD_Q_MONEY,          /* the currency of Settings */
  OBD_Q_TEXT,           /* no number: a status in words */
  OBD_N_QUANTITIES
} ObdQuantity;

/* the choices, per group of quantities; the first of each is the metric one */
typedef enum { OBD_UNITS_METRIC, OBD_UNITS_IMPERIAL } ObdSpeedUnits;               /* km/h, km | mph, mi */
typedef enum { OBD_CONS_L100KM, OBD_CONS_KML, OBD_CONS_MPG } ObdConsumptionUnits; /* L/100 km | km/L | mpg (US) */
typedef enum { OBD_VOL_LITRES, OBD_VOL_GALLONS } ObdVolumeUnits;                  /* L | gal (US) */
typedef enum { OBD_PRES_KPA, OBD_PRES_PSI, OBD_PRES_BAR } ObdPressureUnits;
typedef enum { OBD_FLOW_GS, OBD_FLOW_KGH } ObdFlowUnits;
typedef enum { OBD_TEMP_C, OBD_TEMP_F } ObdTemperatureUnits;
typedef enum { OBD_ACCEL_G, OBD_ACCEL_MS2 } ObdAccelerationUnits;
typedef enum { OBD_POWER_HP, OBD_POWER_KW } ObdPowerUnits;
typedef enum { OBD_TORQUE_NM, OBD_TORQUE_LBFT } ObdTorqueUnits;

typedef struct {
  ObdSpeedUnits        speed;
  ObdConsumptionUnits  consumption;
  ObdVolumeUnits       volume;
  ObdPressureUnits     pressure;
  ObdFlowUnits         flow;
  ObdTemperatureUnits  temperature;
  ObdAccelerationUnits acceleration;
  ObdPowerUnits        power;
  ObdTorqueUnits       torque;
  char                *currency;    /* "$", "€": what fuel costs are in */
} ObdUnits;

/* the process's units (Settings changes them); metric until set */
ObdUnits   *obd_units_get      (void);

/* `value` of `quantity` (in its metric unit) in the unit chosen; NaN stays NaN */
double      obd_units_convert  (const ObdUnits *u, ObdQuantity quantity, double value);
/* the other way: a value in the unit chosen back to the metric one (a gauge's range typed by the user) */
double      obd_units_to_base  (const ObdUnits *u, ObdQuantity quantity, double value);
/* the unit's symbol as shown ("km/h", "°F", "L/100km"); "" for none. Static or the currency string. */
const char *obd_units_symbol   (const ObdUnits *u, ObdQuantity quantity);
/* the value converted and written with `digits` decimals (in the unit chosen; mpg and km/L one decimal fewer at most
 * where it helps), without the unit; "—" for NaN. Newly allocated. */
char       *obd_units_format   (const ObdUnits *u, ObdQuantity quantity, double value, int digits);

/* fuel: what a litre of it weighs and how much air burns a gram of it (stoichiometric), for consumption from the
 * air's flow */
typedef enum {
  OBD_FUEL_GASOLINE,
  OBD_FUEL_DIESEL,
  OBD_FUEL_ELECTRIC,
  OBD_FUEL_ETHANOL,
  OBD_FUEL_METHANOL,
  OBD_FUEL_PROPANE,
  OBD_FUEL_METHANE,
  OBD_FUEL_FLEX,
  OBD_FUEL_HYBRID,
  OBD_N_FUELS
} ObdFuel;

double      obd_fuel_afr       (ObdFuel fuel);    /* g of air per g of fuel */
double      obd_fuel_density   (ObdFuel fuel);    /* g per L */
const char *obd_fuel_key       (ObdFuel fuel);    /* "gasoline", for the files */
ObdFuel     obd_fuel_from_key  (const char *key);

G_END_DECLS
