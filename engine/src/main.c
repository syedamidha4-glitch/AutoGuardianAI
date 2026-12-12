#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>

typedef struct {
    int    time_s;          /* seconds since start */
    double engine_temp_c;   /* engine temperature, Celsius */
    double coolant_temp_c;  /* coolant temperature, Celsius */
    int    rpm;             /* engine revolutions per minute */
    double speed_kmh;       /* vehicle speed */
    double battery_v;       /* battery voltage */
    double fuel_l;          /* fuel left, litres */
    int    fan_on;          /* cooling fan: 1 = running, 0 = not running */
    int    sensors_ok;      /* sensor link: 1 = data arriving, 0 = lost */
} VehicleReading;

void print_reading(const VehicleReading *r)
{
    printf("[SIMULATED] t=%ds temp=%.1fC coolant=%.1fC rpm=%d speed=%.0fkm/h "
           "batt=%.1fV fuel=%.1fL fan=%s sensors=%s\n",
           r->time_s, r->engine_temp_c, r->coolant_temp_c, r->rpm,
           r->speed_kmh, r->battery_v, r->fuel_l,
           r->fan_on ? "ON" : "OFF",
           r->sensors_ok ? "OK" : "LOST");
    fflush(stdout);
}

/* Scenario 1: a healthy car. Same numbers every run (no randomness). */
VehicleReading simulate_normal(int t)
{
    VehicleReading r;
    r.time_s         = t;
    r.engine_temp_c  = 90.0 + (t % 4) * 0.5;
    r.coolant_temp_c = 88.0 + (t % 4) * 0.4;
    r.rpm            = 2200 + (t % 3) * 50;
    r.speed_kmh      = 60.0;
    r.battery_v      = 13.8;
    r.fuel_l         = 35.0 - t * 0.01;
    r.fan_on         = 1;
    r.sensors_ok     = 1;
    return r;
}

typedef enum { STATUS_NORMAL, STATUS_WARNING, STATUS_CRITICAL, STATUS_UNAVAILABLE } Status;

#define TEMP_WARN_C 105.0   /* configurable example limit */
#define TEMP_CRIT_C 115.0   /* configurable example limit */

const char *status_name(Status s)
{
    switch (s) {
        case STATUS_NORMAL:   return "NORMAL";
        case STATUS_WARNING:  return "WARNING";
        case STATUS_CRITICAL: return "CRITICAL";
        default:              return "SENSOR UNAVAILABLE";
    }
}

Status check_engine_temp(const VehicleReading *r)
{
    if (!r->sensors_ok) return STATUS_UNAVAILABLE;
    if (r->engine_temp_c >= TEMP_CRIT_C) return STATUS_CRITICAL;
    if (r->engine_temp_c >= TEMP_WARN_C) return STATUS_WARNING;
    return STATUS_NORMAL;
}

/* Scenario 2: engine temperature climbs steadily. */
VehicleReading simulate_overheat(int t)
{
    VehicleReading r = simulate_normal(t);
    r.engine_temp_c  = 90.0 + t * 1.0;   /* rises 1 C every second */
    r.coolant_temp_c = 88.0 + t * 0.9;
    return r;
}

/* Scenario 3: cooling fan stops at t=5 and temperature climbs. */
VehicleReading simulate_fan_failure(int t)
{
    VehicleReading r = simulate_normal(t);
    if (t >= 5) {
        r.fan_on = 0;
        r.engine_temp_c  = 90.0 + (t - 5) * 1.5;
        r.coolant_temp_c = 88.0 + (t - 5) * 1.3;
    }
    return r;
}

/* Looks at fan + temperature TOGETHER. Returns 1 if a fault is reported. */
int check_cooling_fault(const VehicleReading *r)
{
    if (r->sensors_ok && !r->fan_on && r->engine_temp_c >= TEMP_WARN_C) {
        printf("  >> DIAGNOSTIC EVENT: possible cooling-system concern\n");
        printf("     Symptoms : engine temp %.1fC (limit %.0fC) while fan reports OFF\n",
               r->engine_temp_c, TEMP_WARN_C);
        printf("     Possible : fan or fan-control issue, low coolant, blocked airflow\n");
        printf("     Certainty: LOW-MEDIUM (based on simulated readings only)\n");
        printf("     Next step: stop safely if temp becomes critical, then have it inspected\n");
        return 1;
    }
    return 0;
}

#define PREDICT_WINDOW_S   5      /* compare with the temperature 5 seconds ago */
#define PREDICT_HORIZON_S  15.0   /* warn if the limit is closer than this */

/* Estimated seconds until 'limit' is reached. Returns -1 if temp is not rising. */
double estimate_seconds_to_limit(double temp_old, double temp_now,
                                 int window_s, double limit)
{
    double rate = (temp_now - temp_old) / window_s;   /* degrees per second */
    if (rate <= 0.0) return -1.0;
    if (temp_now >= limit) return 0.0;
    return (limit - temp_now) / rate;
}

int main(int argc, char *argv[])
{
    int scenario = 1;
    int t;
    double temp_history[30];   /* engine temp for each second so far */

    if (argc > 1) scenario = atoi(argv[1]);
    printf("[SIMULATED] Running scenario %d\n", scenario);

    for (t = 0; t < 30; t++) {
        VehicleReading r;
        if (scenario == 2)      r = simulate_overheat(t);
        else if (scenario == 3) r = simulate_fan_failure(t);
        else                    r = simulate_normal(t);

        temp_history[t] = r.engine_temp_c;

        print_reading(&r);
        printf("  engine temp status: %s\n", status_name(check_engine_temp(&r)));
        check_cooling_fault(&r);

        if (t >= PREDICT_WINDOW_S && r.sensors_ok && r.engine_temp_c < TEMP_WARN_C) {
            double eta = estimate_seconds_to_limit(temp_history[t - PREDICT_WINDOW_S],
                                                   r.engine_temp_c, PREDICT_WINDOW_S,
                                                   TEMP_WARN_C);
            if (eta >= 0.0 && eta <= PREDICT_HORIZON_S)
                printf("  >> EARLY WARNING: temp is rising, may reach %.0fC in about %.0f s (linear estimate)\n",
                       TEMP_WARN_C, eta);
        }
        sleep(1);
    }
    return 0;
}