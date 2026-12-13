#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <sys/siginfo.h>
#include <time.h>

typedef struct {
    int    time_s;          /* simulator tick number */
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
    r.fuel_l         = 35.0 - t * 0.08;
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

/* Scenario 4: low fuel. Starts with 7 L and burns 0.12 L per tick. */
VehicleReading simulate_low_fuel(int t)
{
    VehicleReading r = simulate_normal(t);
    r.fuel_l = 7.0 - t * 0.12;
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

/* ---------- Smart Fuel Guardian ---------- */
#define TANK_CAPACITY_L       40.0   /* configurable example tank size */
#define FUEL_LOW_PCT          15.0   /* configurable: warning below this percent */
#define FUEL_CRIT_PCT          8.0   /* configurable: critical below this percent */
#define SIM_MINUTES_PER_TICK   1.0   /* demo time compression: 1 tick = 1 minute of driving */
#define FUEL_WINDOW_TICKS      5     /* compare with the fuel level 5 ticks ago */

double fuel_percent(const VehicleReading *r)
{
    return r->fuel_l / TANK_CAPACITY_L * 100.0;
}

Status check_fuel(const VehicleReading *r)
{
    double pct = fuel_percent(r);
    if (!r->sensors_ok)       return STATUS_UNAVAILABLE;
    if (pct <= FUEL_CRIT_PCT) return STATUS_CRITICAL;
    if (pct <= FUEL_LOW_PCT)  return STATUS_WARNING;
    return STATUS_NORMAL;
}

/* Litres per 100 km, from fuel used over the window. Returns -1 if unknown. */
double estimate_consumption_l_per_100km(double fuel_old, double fuel_now,
                                        int window_ticks, double speed_kmh)
{
    double used = fuel_old - fuel_now;
    double distance_km = speed_kmh * (window_ticks * SIM_MINUTES_PER_TICK / 60.0);
    if (used <= 0.0 || distance_km <= 0.0) return -1.0;
    return used / distance_km * 100.0;
}

/* Remaining distance in km. Returns -1 if consumption is unknown. */
double estimate_range_km(double fuel_l, double consumption_l_per_100km)
{
    if (consumption_l_per_100km <= 0.0) return -1.0;
    return fuel_l / consumption_l_per_100km * 100.0;
}

/* ---------- Battery + sensor-link checks ---------- */
#define BATT_WARN_V  12.2   /* configurable example limit */
#define BATT_CRIT_V  11.6   /* configurable example limit */

Status check_battery(const VehicleReading *r)
{
    if (!r->sensors_ok) return STATUS_UNAVAILABLE;
    if (r->battery_v <= BATT_CRIT_V) return STATUS_CRITICAL;
    if (r->battery_v <= BATT_WARN_V) return STATUS_WARNING;
    return STATUS_NORMAL;
}

/* Scenario 5: sensor link drops at t=10 and stays lost. */
VehicleReading simulate_sensor_loss(int t)
{
    VehicleReading r = simulate_normal(t);
    if (t >= 10) r.sensors_ok = 0;
    return r;
}

/* Scenario 6: battery voltage slowly falls. */
VehicleReading simulate_low_battery(int t)
{
    VehicleReading r = simulate_normal(t);
    r.battery_v = 13.8 - t * 0.09;
    return r;
}

/* Reports a diagnostic event when the sensor link is lost. Returns 1 if reported. */
int check_sensor_link(const VehicleReading *r)
{
    if (!r->sensors_ok) {
        printf("  >> DIAGNOSTIC EVENT: sensor communication problem\n");
        printf("     Symptoms : no valid data received this cycle\n");
        printf("     Possible : wiring or connector issue, sensor module fault, bus error\n");
        printf("     Certainty: MEDIUM (readings above are NOT trusted)\n");
        printf("     Next step: check connections; do not rely on displayed values\n");
        return 1;
    }
    return 0;
}

/* Scenario 7: rapid fuel consumption (high burn rate). */
VehicleReading simulate_rapid_fuel(int t)
{
    VehicleReading r = simulate_normal(t);
        r.fuel_l = 24.0 - t * 0.8;   /* burns 0.8 L per tick */   /* burns 0.8 L per tick */
    return r;
}

/* Scenario 8: several problems at the same time. */
VehicleReading simulate_multi_fault(int t)
{
    VehicleReading r = simulate_normal(t);
    if (t >= 3) { r.fan_on = 0; r.engine_temp_c = 90.0 + (t - 3) * 1.5; }
    if (t >= 6) { r.battery_v = 13.8 - (t - 6) * 0.15; }
    r.fuel_l = 9.0 - t * 0.12;
    return r;
}

/* One line of structured data per tick, for the dashboard to read. */
void print_json(int scenario, const VehicleReading *r,
                double eta, double cons, double range)
{
    int cooling = (r->sensors_ok && !r->fan_on && r->engine_temp_c >= TEMP_WARN_C);
    printf("{\"simulated\":true,\"scenario\":%d,\"t\":%d,"
           "\"temp\":%.1f,\"coolant\":%.1f,\"rpm\":%d,\"speed\":%.0f,"
           "\"batt\":%.2f,\"fuel_l\":%.2f,\"fuel_pct\":%.1f,"
           "\"fan\":%d,\"sensors\":%d,"
           "\"temp_status\":\"%s\",\"batt_status\":\"%s\",\"fuel_status\":\"%s\","
           "\"cooling_fault\":%d,\"sensor_fault\":%d,"
           "\"eta_s\":%.1f,\"consumption\":%.1f,\"range_km\":%.1f}\n",
           scenario, r->time_s,
           r->engine_temp_c, r->coolant_temp_c, r->rpm, r->speed_kmh,
           r->battery_v, r->fuel_l, fuel_percent(r),
           r->fan_on, r->sensors_ok,
           status_name(check_engine_temp(r)),
           status_name(check_battery(r)),
           status_name(check_fuel(r)),
           cooling, !r->sensors_ok,
           eta, cons, range);
    fflush(stdout);
}

/* ---------- QNX pulse timer: one tick per second ---------- */
typedef struct {
    int     chid;    /* QNX channel that receives the pulses */
    timer_t timer;   /* QNX/POSIX timer that sends a pulse every period */
} TickTimer;

/* Returns 0 on success, -1 on failure. */
int tick_timer_start(TickTimer *tt, int period_s)
{
    struct sigevent   ev;
    struct itimerspec its;
    int coid;

    tt->chid = ChannelCreate(0);
    if (tt->chid == -1) return -1;

    coid = ConnectAttach(0, 0, tt->chid, _NTO_SIDE_CHANNEL, 0);
    if (coid == -1) return -1;

    SIGEV_PULSE_INIT(&ev, coid, SIGEV_PULSE_PRIO_INHERIT, _PULSE_CODE_MINAVAIL, 0);
    if (timer_create(CLOCK_MONOTONIC, &ev, &tt->timer) == -1) return -1;

    its.it_value.tv_sec     = period_s;
    its.it_value.tv_nsec    = 0;
    its.it_interval.tv_sec  = period_s;
    its.it_interval.tv_nsec = 0;
    return timer_settime(tt->timer, 0, &its, NULL);
}

/* Blocks until the next timer pulse arrives. */
void tick_timer_wait(TickTimer *tt)
{
    struct _pulse pulse;
    MsgReceive(tt->chid, &pulse, sizeof(pulse), NULL);
}

int main(int argc, char *argv[])
{
    int scenario = 1;
    int json = 0;
    int t;
    TickTimer tick;
    int use_timer;
    double temp_history[30];   /* engine temp for each tick so far */
    double fuel_history[30];   /* fuel litres for each tick so far */

    if (argc > 1) scenario = atoi(argv[1]);
    if (argc > 2 && strcmp(argv[2], "json") == 0) json = 1;

    use_timer = (tick_timer_start(&tick, 1) == 0);
    if (!json) {
        printf("[SIMULATED] Running scenario %d\n", scenario);
        printf("Tick source: %s\n", use_timer ? "QNX pulse timer (1 s)" : "sleep() fallback");
    }

    for (t = 0; t < 30; t++) {
        VehicleReading r;
        double eta = -1.0, cons = -1.0, range = -1.0;

        if (scenario == 2)      r = simulate_overheat(t);
        else if (scenario == 3) r = simulate_fan_failure(t);
        else if (scenario == 4) r = simulate_low_fuel(t);
        else if (scenario == 5) r = simulate_sensor_loss(t);
        else if (scenario == 6) r = simulate_low_battery(t);
        else if (scenario == 7) r = simulate_rapid_fuel(t);
        else if (scenario == 8) r = simulate_multi_fault(t);
        else                    r = simulate_normal(t);

        temp_history[t] = r.engine_temp_c;
        fuel_history[t] = r.fuel_l;

        /* overheating prediction */
        if (t >= PREDICT_WINDOW_S && r.sensors_ok && r.engine_temp_c < TEMP_WARN_C) {
            eta = estimate_seconds_to_limit(temp_history[t - PREDICT_WINDOW_S],
                                            r.engine_temp_c, PREDICT_WINDOW_S,
                                            TEMP_WARN_C);
            if (eta > PREDICT_HORIZON_S) eta = -1.0;
        }
        /* fuel consumption and range */
        if (t >= FUEL_WINDOW_TICKS) {
            cons  = estimate_consumption_l_per_100km(fuel_history[t - FUEL_WINDOW_TICKS],
                                                     r.fuel_l, FUEL_WINDOW_TICKS,
                                                     r.speed_kmh);
            range = estimate_range_km(r.fuel_l, cons);
        }

        if (json) {
            print_json(scenario, &r, eta, cons, range);
        } else {
            Status fs = check_fuel(&r);
            print_reading(&r);
            printf("  engine temp status: %s\n", status_name(check_engine_temp(&r)));
            check_cooling_fault(&r);
            printf("  battery status: %s\n", status_name(check_battery(&r)));
            check_sensor_link(&r);
            if (eta >= 0.0)
                printf("  >> EARLY WARNING: temp is rising, may reach %.0fC in about %.0f s (linear estimate)\n",
                       TEMP_WARN_C, eta);
            printf("  fuel: %.1f L (%.0f%%) status: %s\n",
                   r.fuel_l, fuel_percent(&r), status_name(fs));
            if (range >= 0.0)
                printf("  fuel estimate: %.1f L/100km, range about %.0f km (rough estimate)\n",
                       cons, range);
            if (fs == STATUS_WARNING || fs == STATUS_CRITICAL)
                printf("  >> FUEL WARNING: fuel is low, plan a refuel stop soon\n");
        }

        if (use_timer) tick_timer_wait(&tick);
        else           sleep(1);
    }
    return 0;
}