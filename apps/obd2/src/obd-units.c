/* The units the values are shown in (obd-units.h) */
#include "obd-units.h"

#include <math.h>
#include <string.h>

#define KM_PER_MILE    1.609344
#define L_PER_GALLON   3.785411784     /* the US gallon */
#define KPA_PER_PSI    6.894757293
#define KW_PER_HP      0.745699872     /* mechanical horsepower */
#define NM_PER_LBFT    1.355817948
#define STANDARD_G     9.80665

ObdUnits *
obd_units_get (void)
{
  static ObdUnits units;

  if (!units.currency)
    units.currency = g_strdup ("$");
  return &units;
}

double
obd_units_convert (const ObdUnits *u, ObdQuantity quantity, double v)
{
  if (isnan (v))
    return v;
  switch (quantity) {
  case OBD_Q_SPEED:
  case OBD_Q_DISTANCE:
    return u->speed == OBD_UNITS_IMPERIAL ? v / KM_PER_MILE : v;
  case OBD_Q_TEMPERATURE:
    return u->temperature == OBD_TEMP_F ? v * 9 / 5 + 32 : v;
  case OBD_Q_PRESSURE:
    return u->pressure == OBD_PRES_PSI ? v / KPA_PER_PSI : u->pressure == OBD_PRES_BAR ? v / 100 : v;
  case OBD_Q_FLOW:
    return u->flow == OBD_FLOW_KGH ? v * 3.6 : v;
  case OBD_Q_VOLUME:
    return u->volume == OBD_VOL_GALLONS ? v / L_PER_GALLON : v;
  case OBD_Q_FUEL_RATE:
    return u->volume == OBD_VOL_GALLONS ? v / L_PER_GALLON : v;
  case OBD_Q_CONSUMPTION:
    /* L/100 km to km/L and mpg are reciprocals: none burnt is no figure */
    if (u->consumption == OBD_CONS_L100KM)
      return v;
    if (v <= 0)
      return NAN;
    return u->consumption == OBD_CONS_KML ? 100 / v : 100 * L_PER_GALLON / (KM_PER_MILE * v);
  case OBD_Q_ACCELERATION:
    return u->acceleration == OBD_ACCEL_G ? v / STANDARD_G : v;
  case OBD_Q_POWER:
    return u->power == OBD_POWER_HP ? v / KW_PER_HP : v;
  case OBD_Q_TORQUE:
    return u->torque == OBD_TORQUE_LBFT ? v / NM_PER_LBFT : v;
  default:
    return v;
  }
}

double
obd_units_to_base (const ObdUnits *u, ObdQuantity quantity, double v)
{
  if (isnan (v))
    return v;
  switch (quantity) {
  case OBD_Q_SPEED:
  case OBD_Q_DISTANCE:
    return u->speed == OBD_UNITS_IMPERIAL ? v * KM_PER_MILE : v;
  case OBD_Q_TEMPERATURE:
    return u->temperature == OBD_TEMP_F ? (v - 32) * 5 / 9 : v;
  case OBD_Q_PRESSURE:
    return u->pressure == OBD_PRES_PSI ? v * KPA_PER_PSI : u->pressure == OBD_PRES_BAR ? v * 100 : v;
  case OBD_Q_FLOW:
    return u->flow == OBD_FLOW_KGH ? v / 3.6 : v;
  case OBD_Q_VOLUME:
  case OBD_Q_FUEL_RATE:
    return u->volume == OBD_VOL_GALLONS ? v * L_PER_GALLON : v;
  case OBD_Q_CONSUMPTION:
    if (u->consumption == OBD_CONS_L100KM)
      return v;
    if (v <= 0)
      return NAN;
    return u->consumption == OBD_CONS_KML ? 100 / v : 100 * L_PER_GALLON / (KM_PER_MILE * v);
  case OBD_Q_ACCELERATION:
    return u->acceleration == OBD_ACCEL_G ? v * STANDARD_G : v;
  case OBD_Q_POWER:
    return u->power == OBD_POWER_HP ? v * KW_PER_HP : v;
  case OBD_Q_TORQUE:
    return u->torque == OBD_TORQUE_LBFT ? v * NM_PER_LBFT : v;
  default:
    return v;
  }
}

const char *
obd_units_symbol (const ObdUnits *u, ObdQuantity quantity)
{
  switch (quantity) {
  case OBD_Q_SPEED:        return u->speed == OBD_UNITS_IMPERIAL ? "mph" : "km/h";
  case OBD_Q_DISTANCE:     return u->speed == OBD_UNITS_IMPERIAL ? "mi" : "km";
  case OBD_Q_TEMPERATURE:  return u->temperature == OBD_TEMP_F ? "°F" : "°C";
  case OBD_Q_PRESSURE:     return u->pressure == OBD_PRES_PSI ? "psi" : u->pressure == OBD_PRES_BAR ? "bar" : "kPa";
  case OBD_Q_FLOW:         return u->flow == OBD_FLOW_KGH ? "kg/h" : "g/s";
  case OBD_Q_VOLUME:       return u->volume == OBD_VOL_GALLONS ? "gal" : "L";
  case OBD_Q_FUEL_RATE:    return u->volume == OBD_VOL_GALLONS ? "gal/h" : "L/h";
  case OBD_Q_CONSUMPTION:
    return u->consumption == OBD_CONS_KML ? "km/L" : u->consumption == OBD_CONS_MPG ? "mpg" : "L/100km";
  case OBD_Q_ACCELERATION: return u->acceleration == OBD_ACCEL_G ? "g" : "m/s²";
  case OBD_Q_POWER:        return u->power == OBD_POWER_HP ? "hp" : "kW";
  case OBD_Q_TORQUE:       return u->torque == OBD_TORQUE_LBFT ? "lb·ft" : "N·m";
  case OBD_Q_PERCENT:      return "%";
  case OBD_Q_RPM:          return "rpm";
  case OBD_Q_VOLTAGE:      return "V";
  case OBD_Q_CURRENT:      return "mA";
  case OBD_Q_SECONDS:      return "s";
  case OBD_Q_MINUTES:      return "min";
  case OBD_Q_DEGREES:      return "°";
  case OBD_Q_RATIO:        return "λ";
  case OBD_Q_MG_STROKE:    return "mg/stroke";
  case OBD_Q_MONEY:        return u->currency ? u->currency : "";
  default:                 return "";
  }
}

char *
obd_units_format (const ObdUnits *u, ObdQuantity quantity, double value, int digits)
{
  double v = obd_units_convert (u, quantity, value);

  if (isnan (v) || isinf (v))
    return g_strdup ("—");
  /* a pressure in bar needs two more decimals than in kPa to say as much, psi one; g one or two more than m/s² */
  if (quantity == OBD_Q_PRESSURE && u->pressure == OBD_PRES_BAR)
    digits += 2;
  else if (quantity == OBD_Q_PRESSURE && u->pressure == OBD_PRES_PSI)
    digits += 1;
  else if (quantity == OBD_Q_ACCELERATION && u->acceleration == OBD_ACCEL_G)
    digits += 1;
  digits = CLAMP (digits, 0, 4);
  /* never "-0" */
  if (fabs (v) < 0.5 * pow (10, -digits))
    v = 0;
  return g_strdup_printf ("%.*f", digits, v);
}

/* ---- fuel ---- */

static const struct {
  const char *key;
  double      afr, density;
} fuels[OBD_N_FUELS] = {
  [OBD_FUEL_GASOLINE] = { "gasoline", 14.7, 745 },
  [OBD_FUEL_DIESEL]   = { "diesel",   14.5, 832 },
  [OBD_FUEL_ELECTRIC] = { "electric", 0,    0 },
  [OBD_FUEL_ETHANOL]  = { "ethanol",  9.0,  789 },
  [OBD_FUEL_METHANOL] = { "methanol", 6.4,  792 },
  [OBD_FUEL_PROPANE]  = { "propane",  15.5, 510 },
  [OBD_FUEL_METHANE]  = { "methane",  17.2, 1000 },   /* a gas: what is burnt is counted in kg, shown as "L" */
  [OBD_FUEL_FLEX]     = { "flex",     14.7, 745 },
  [OBD_FUEL_HYBRID]   = { "hybrid",   14.7, 745 },
};

double
obd_fuel_afr (ObdFuel fuel)
{
  return fuel < OBD_N_FUELS ? fuels[fuel].afr : 14.7;
}

double
obd_fuel_density (ObdFuel fuel)
{
  return fuel < OBD_N_FUELS ? fuels[fuel].density : 745;
}

const char *
obd_fuel_key (ObdFuel fuel)
{
  return fuel < OBD_N_FUELS ? fuels[fuel].key : "gasoline";
}

ObdFuel
obd_fuel_from_key (const char *key)
{
  for (int i = 0; key && i < OBD_N_FUELS; i++)
    if (!strcmp (fuels[i].key, key))
      return i;
  return OBD_FUEL_GASOLINE;
}
