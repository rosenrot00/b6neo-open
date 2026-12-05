#include "lithium_logic.h"
#include "../ui/naion_profile.h"

#include <stddef.h>

/* Each chemistry defines selectable targets and separate protection limits.
 * The Na-ion charge default is 3.45 V. Use the cell's data sheet to select a
 * higher target. */
static const LithiumVoltageLimits limits[] = {
    {4150u, 4250u, 3750u, 3900u, 3000u, 3400u, 2600u, 4270u},
    {4050u, 4250u, 3700u, 3850u, 2900u, 3300u, 2400u, 4200u},
    {3580u, 3700u, 3250u, 3400u, 2600u, 3000u, 1800u, 3700u},
    {4250u, 4500u, 3850u, 3950u, 3100u, 3500u, 2700u, 4400u},
    [LITHIUM_NAION] = {3200u, 3950u, 3000u, 3300u,
                       NAION_DISCHARGE_MIN_MV, NAION_DISCHARGE_MAX_MV,
                       NAION_DISCHARGE_GUARD_MV, 4000u}
};

const LithiumVoltageLimits *lithium_voltage_limits(LithiumChemistry chemistry)
{
    return ((unsigned)chemistry <= LITHIUM_LIHV ||
            chemistry == LITHIUM_NAION) ? &limits[chemistry] : NULL;
}

bool lithium_target_valid(LithiumChemistry chemistry, LithiumMode mode,
                          uint16_t target_mv)
{
    const LithiumVoltageLimits *profile = lithium_voltage_limits(chemistry);
    if (!profile) return false;
    switch (mode) {
    case LITHIUM_BALANCE_CHARGE:
    case LITHIUM_CHARGE:
        return target_mv >= profile->charge_min_mv && target_mv <= profile->charge_max_mv &&
               (target_mv - profile->charge_min_mv) % 10u == 0u;
    case LITHIUM_STORAGE:
        return target_mv >= profile->storage_min_mv && target_mv <= profile->storage_max_mv &&
               (target_mv - profile->storage_min_mv) % 10u == 0u;
    case LITHIUM_DISCHARGE:
        return target_mv >= profile->discharge_min_mv && target_mv <= profile->discharge_max_mv &&
               (target_mv - profile->discharge_min_mv) % 100u == 0u;
    }
    return false;
}

LithiumFault lithium_storage_direction(uint16_t minimum_mv, uint16_t maximum_mv,
    uint16_t target_mv, LithiumDirection *direction)
{
    const bool low = minimum_mv + 10u < target_mv;
    const bool high = maximum_mv > target_mv + 10u;
    *direction = LITHIUM_OUTPUT_OFF;
    if (low && high) return LITHIUM_CELL_SPREAD_FAULT;
    if (high) *direction = LITHIUM_OUTPUT_DISCHARGE;
    else if (low) *direction = LITHIUM_OUTPUT_CHARGE;
    return LITHIUM_NO_FAULT;
}

unsigned lithium_status_code(LithiumFault fault)
{
    switch (fault) {
    case LITHIUM_CELL_FAULT: return 4u;
    case LITHIUM_CELL_SPREAD_FAULT: return 18u;
    case LITHIUM_CAPACITY_LIMIT: return 6u;
    case LITHIUM_TIME_LIMIT: return 7u;
    default: return 0u;
    }
}

const char *lithium_fault_message(LithiumFault fault)
{
    switch (fault) {
    case LITHIUM_CELL_FAULT: return "Cell Error!";
    case LITHIUM_CELL_SPREAD_FAULT: return "Cell Volt Diff.!";
    case LITHIUM_CAPACITY_LIMIT: return "Capacity Limit!";
    case LITHIUM_TIME_LIMIT: return "Time Limit!";
    default: return "";
    }
}

static LithiumOutput output_of(const LithiumProgram *program)
{
    LithiumOutput output = {
        .phase = LITHIUM_IDLE, .fault = LITHIUM_NO_FAULT,
        .direction = LITHIUM_OUTPUT_OFF
    };
    if (!program) {
        output.phase = LITHIUM_FAULT;
        output.fault = LITHIUM_BAD_CONFIG;
        return output;
    }
    output.phase = program->phase;
    output.fault = program->fault;
    output.direction = program->direction;
    output.current_setpoint_ma = program->current_setpoint_ma;
    output.voltage_setpoint_mv = program->voltage_setpoint_mv;
    output.capacity_mah = program->capacity_mah;
    return output;
}

LithiumOutput lithium_output(const LithiumProgram *program)
{ return output_of(program); }

static LithiumOutput fail(LithiumProgram *program, LithiumFault fault)
{
    program->phase = LITHIUM_FAULT;
    program->fault = fault;
    program->direction = LITHIUM_OUTPUT_OFF;
    program->current_setpoint_ma = 0u;
    program->voltage_setpoint_mv = 0u;
    return output_of(program);
}

static LithiumOutput finish(LithiumProgram *program)
{
    program->phase = LITHIUM_DONE;
    program->direction = LITHIUM_OUTPUT_OFF;
    program->current_setpoint_ma = 0u;
    program->voltage_setpoint_mv = 0u;
    return output_of(program);
}

bool lithium_config_valid(const LithiumConfig *config)
{
    if (!config || !lithium_voltage_limits(config->chemistry) ||
        config->mode > LITHIUM_DISCHARGE ||
        config->cells < 1u || config->cells > 6u ||
        config->charge_current_ma < lithium_min_charge_current_ma(config->chemistry) ||
        config->charge_current_ma > 10000u ||
        config->discharge_current_ma < 100u ||
        config->discharge_current_ma > 2000u ||
        config->available_power_mw < 1000u ||
        config->available_power_mw > 200000u ||
        config->discharge_power_limit_mw < 1000u ||
        config->discharge_power_limit_mw > 30000u ||
        config->input_min_mv < 5000u ||
        config->input_max_mv > 30000u ||
        config->input_min_mv >= config->input_max_mv ||
        config->device_temp_cutoff_decic < 400 ||
        config->device_temp_cutoff_decic > 650 ||
        (config->time_limit_ms != 0u && config->time_limit_ms < 1000u) ||
        config->time_limit_ms > 43200000u ||
        (config->capacity_limit_mah != 0u &&
         config->capacity_limit_mah < 100u) ||
        config->capacity_limit_mah > 50000u)
        return false;

    const LithiumVoltageLimits *chem = &limits[config->chemistry];
    uint16_t target = config->target_cell_mv;
    bool in_menu_range;
    switch (config->mode) {
    case LITHIUM_BALANCE_CHARGE:
    case LITHIUM_CHARGE:
        in_menu_range = target >= chem->charge_min_mv &&
                        target <= chem->charge_max_mv;
        /* Reject targets above the individual-cell guard. The regulator
         * cannot safely reach them. */
        return in_menu_range && target <= chem->guard_max_mv;
    case LITHIUM_STORAGE:
        return target >= chem->storage_min_mv &&
               target <= chem->storage_max_mv;
    case LITHIUM_DISCHARGE:
        return target >= chem->discharge_min_mv &&
               target <= chem->discharge_max_mv;
    }
    return false;
}

LithiumOutput lithium_start(LithiumProgram *program,
                            const LithiumConfig *config, uint32_t now_ms)
{
    if (!program) return output_of(NULL);
    program->phase = LITHIUM_IDLE;
    program->fault = LITHIUM_NO_FAULT;
    program->direction = LITHIUM_OUTPUT_OFF;
    program->current_setpoint_ma = 0u;
    program->voltage_setpoint_mv = 0u;
    program->started_ms = now_ms;
    program->last_step_ms = now_ms;
    program->settle_started_ms = now_ms;
    program->capacity_mah = 0u;
    program->capacity_ma_ms_remainder = 0u;
    program->transition_count = 0u;
    program->ramp_count = 0u;
    program->overcurrent_count = 0u;
    program->started = false;
    if (!lithium_config_valid(config)) {
        if (config && lithium_voltage_limits(config->chemistry) &&
            (config->mode == LITHIUM_CHARGE ||
             config->mode == LITHIUM_BALANCE_CHARGE) &&
            config->target_cell_mv > limits[config->chemistry].guard_max_mv)
            return fail(program, LITHIUM_UNSUPPORTED_TARGET);
        return fail(program, LITHIUM_BAD_CONFIG);
    }
    program->config = *config;
    program->phase = LITHIUM_SETTLE;
    program->started_ms = now_ms;
    program->last_step_ms = now_ms;
    program->settle_started_ms = now_ms;
    program->started = true;
    return output_of(program);
}

LithiumOutput lithium_stop(LithiumProgram *program)
{
    if (!program) return output_of(NULL);
    program->phase = LITHIUM_STOPPED;
    program->direction = LITHIUM_OUTPUT_OFF;
    program->current_setpoint_ma = 0u;
    program->voltage_setpoint_mv = 0u;
    return output_of(program);
}

static LithiumFault validate(const LithiumProgram *program,
                             const LithiumMeasurement *measurement,
                             uint16_t *minimum_mv,
                             uint16_t *maximum_mv)
{
    if (!measurement || !measurement->input_valid)
        return LITHIUM_INPUT_FAULT;
    if (measurement->input_mv < program->config.input_min_mv ||
        measurement->input_mv > program->config.input_max_mv)
        return LITHIUM_INPUT_FAULT;
    if (!measurement->pack_valid || measurement->pack_mv == 0u)
        return LITHIUM_PACK_FAULT;
    if (!measurement->current_valid)
        return LITHIUM_CURRENT_FAULT;
    if (!measurement->temperature_valid ||
        measurement->device_temp_decic < -200 ||
        measurement->device_temp_decic >
            program->config.device_temp_cutoff_decic)
        return LITHIUM_TEMPERATURE_FAULT;

    /* This output policy requires a valid reading for every selected cell,
     * including in Charge mode. */
    if (!measurement->cells_valid ||
        measurement->cell_count != program->config.cells)
        return LITHIUM_CELL_FAULT;

    uint16_t minimum = UINT16_MAX, maximum = 0u;
    uint32_t sum = 0u;
    const LithiumVoltageLimits *chem = &limits[program->config.chemistry];
    for (unsigned i = 0u; i < measurement->cell_count; ++i) {
        uint16_t value = measurement->cell_mv[i];
        if (value < chem->guard_min_mv ||
            (program->config.chemistry == LITHIUM_NAION &&
             (program->config.mode == LITHIUM_CHARGE ||
              program->config.mode == LITHIUM_BALANCE_CHARGE ||
              program->direction == LITHIUM_OUTPUT_CHARGE) &&
             value < NAION_CHARGE_FLOOR_MV))
            return LITHIUM_UNDERVOLTAGE;
        if (value > chem->guard_max_mv) return LITHIUM_OVERVOLTAGE;
        if (value < minimum) minimum = value;
        if (value > maximum) maximum = value;
        sum += value;
    }
    if ((uint16_t)(maximum - minimum) > 600u)
        return LITHIUM_CELL_SPREAD_FAULT;
    uint32_t pack = measurement->pack_mv;
    if (pack + 300u < sum || sum + 300u < pack)
        return LITHIUM_PACK_FAULT;
    *minimum_mv = minimum;
    *maximum_mv = maximum;
    return LITHIUM_NO_FAULT;
}

static LithiumFault charge_control_fault(
    const LithiumProgram *program, const LithiumMeasurement *measurement)
{
    uint16_t expected = (uint16_t)(
        (uint32_t)program->config.target_cell_mv * program->config.cells);
    if (!measurement->charge_voltage_limit_valid ||
        measurement->charge_voltage_limit_mv != expected)
        return LITHIUM_VOLTAGE_CONTROL_FAULT;
    if (program->config.mode == LITHIUM_BALANCE_CHARGE &&
        !measurement->balance_control_valid)
        return LITHIUM_BALANCER_FAULT;
    return LITHIUM_NO_FAULT;
}

static uint16_t current_cap(const LithiumProgram *program,
                            uint16_t pack_mv, bool discharge)
{
    uint32_t power = discharge ? program->config.discharge_power_limit_mw
                               : program->config.available_power_mw;
    uint32_t from_power = power * 1000u / pack_mv;
    uint32_t from_user = discharge ? program->config.discharge_current_ma
                                   : program->config.charge_current_ma;
    if (from_power < from_user) from_user = from_power;
    return (uint16_t)from_user;
}

static void enter_charge(LithiumProgram *program)
{
    program->phase = LITHIUM_CHARGE_CC;
    program->direction = LITHIUM_OUTPUT_CHARGE;
    program->current_setpoint_ma = program->config.charge_current_ma <
        STANDARD_MIN_CHARGE_MA ? program->config.charge_current_ma :
                                 STANDARD_MIN_CHARGE_MA;
    program->voltage_setpoint_mv =
        (uint16_t)((uint32_t)program->config.target_cell_mv *
                   program->config.cells);
    program->transition_count = 0u;
    program->ramp_count = 0u;
}

static void enter_discharge(LithiumProgram *program)
{
    program->phase = LITHIUM_DISCHARGE_CC;
    program->direction = LITHIUM_OUTPUT_DISCHARGE;
    program->current_setpoint_ma = 100u;
    program->voltage_setpoint_mv = 0u;
    program->transition_count = 0u;
    program->ramp_count = 0u;
}

static void enter_settle(LithiumProgram *program, uint32_t now_ms)
{
    program->phase = LITHIUM_SETTLE;
    program->direction = LITHIUM_OUTPUT_OFF;
    program->current_setpoint_ma = 0u;
    program->voltage_setpoint_mv = 0u;
    program->transition_count = 0u;
    program->settle_started_ms = now_ms;
}

LithiumOutput lithium_step(LithiumProgram *program,
                           const LithiumMeasurement *measurement,
                           uint32_t now_ms)
{
    if (!program || !program->started) return output_of(NULL);
    if (program->phase == LITHIUM_FAULT ||
        program->phase == LITHIUM_DONE ||
        program->phase == LITHIUM_STOPPED)
        return output_of(program);

    uint32_t elapsed = now_ms - program->last_step_ms;
    if (elapsed == 0u) return fail(program, LITHIUM_STALE_MEASUREMENT);
    if (elapsed > 100u) return fail(program, LITHIUM_STALE_MEASUREMENT);
    program->last_step_ms = now_ms;
    if (program->config.time_limit_ms != 0u &&
        (uint32_t)(now_ms - program->started_ms) >=
        program->config.time_limit_ms)
        return fail(program, LITHIUM_TIME_LIMIT);

    uint16_t minimum, maximum;
    LithiumFault measurement_fault = validate(program, measurement,
                                               &minimum, &maximum);
    if (measurement_fault != LITHIUM_NO_FAULT)
        return fail(program, measurement_fault);
    if (program->phase == LITHIUM_CHARGE_CC ||
        program->phase == LITHIUM_CHARGE_CV) {
        LithiumFault control_fault = charge_control_fault(program,
                                                          measurement);
        if (control_fault != LITHIUM_NO_FAULT)
            return fail(program, control_fault);
    }
    if (program->direction == LITHIUM_OUTPUT_OFF &&
        measurement->current_ma > 100u)
        return fail(program, LITHIUM_CURRENT_FAULT);

    if (program->direction != LITHIUM_OUTPUT_OFF) {
        uint32_t ma_ms = program->capacity_ma_ms_remainder +
                         (uint32_t)measurement->current_ma * elapsed;
        while (ma_ms >= 3600000u) {
            ++program->capacity_mah;
            ma_ms -= 3600000u;
        }
        program->capacity_ma_ms_remainder = ma_ms;
        if (program->config.capacity_limit_mah != 0u &&
            program->capacity_mah >= program->config.capacity_limit_mah)
            return fail(program, LITHIUM_CAPACITY_LIMIT);
        if (measurement->current_ma >
            (uint32_t)program->current_setpoint_ma + 500u) {
            if (++program->overcurrent_count >= 3u)
                return fail(program, LITHIUM_CURRENT_FAULT);
        } else {
            program->overcurrent_count = 0u;
        }
    }

    uint16_t cap;
    switch (program->phase) {
    case LITHIUM_SETTLE:
        if (program->config.mode == LITHIUM_STORAGE &&
            (uint32_t)(now_ms - program->settle_started_ms) < 250u)
            break;
        if (program->config.mode == LITHIUM_STORAGE) {
            LithiumDirection direction;
            LithiumFault fault = lithium_storage_direction(minimum, maximum,
                program->config.target_cell_mv, &direction);
            if (fault != LITHIUM_NO_FAULT) return fail(program, fault);
            if (direction == LITHIUM_OUTPUT_DISCHARGE) enter_discharge(program);
            else if (direction == LITHIUM_OUTPUT_CHARGE) {
                if (program->config.chemistry == LITHIUM_NAION &&
                    minimum < NAION_CHARGE_FLOOR_MV)
                    return fail(program, LITHIUM_UNDERVOLTAGE);
                LithiumFault control_fault = charge_control_fault(
                    program, measurement);
                if (control_fault != LITHIUM_NO_FAULT)
                    return fail(program, control_fault);
                enter_charge(program);
            }
            else return finish(program);
        } else if (program->config.mode == LITHIUM_DISCHARGE) {
            if (program->config.chemistry == LITHIUM_NAION &&
                minimum <= program->config.target_cell_mv)
                return finish(program);
            enter_discharge(program);
        } else {
            LithiumFault control_fault = charge_control_fault(
                program, measurement);
            if (control_fault != LITHIUM_NO_FAULT)
                return fail(program, control_fault);
            if (maximum > program->config.target_cell_mv + 20u)
                return fail(program, LITHIUM_OVERVOLTAGE);
            if (minimum + 5u >= program->config.target_cell_mv)
                return finish(program);
            enter_charge(program);
        }
        break;

    case LITHIUM_CHARGE_CC:
        cap = current_cap(program, measurement->pack_mv, false);
        if (cap < program->config.charge_current_ma &&
            cap < STANDARD_MIN_CHARGE_MA)
            return fail(program, LITHIUM_INPUT_FAULT);
        /* Stop on cell spread if one tap is already at target. Continuing
         * at the minimum current would still charge the highest cell. */
        if (maximum > program->config.target_cell_mv + 20u)
            return fail(program, LITHIUM_OVERVOLTAGE);
        if (maximum >= program->config.target_cell_mv &&
            minimum + 20u < program->config.target_cell_mv)
            return fail(program, LITHIUM_CELL_SPREAD_FAULT);
        if (program->current_setpoint_ma > cap)
            program->current_setpoint_ma = cap;
        else if (++program->ramp_count > 10u) {
            program->ramp_count = 0u;
            if (program->current_setpoint_ma + 5u <= cap)
                program->current_setpoint_ma += 5u;
        }
        if (program->config.mode == LITHIUM_STORAGE &&
            minimum + 10u >= program->config.target_cell_mv) {
            enter_settle(program, now_ms);
            break;
        }
        if (maximum >= program->config.target_cell_mv) {
            if (++program->transition_count > 10u) {
                program->phase = LITHIUM_CHARGE_CV;
                program->transition_count = 0u;
            }
        } else program->transition_count = 0u;
        break;

    case LITHIUM_CHARGE_CV:
        cap = current_cap(program, measurement->pack_mv, false);
        if (cap < program->config.charge_current_ma &&
            cap < STANDARD_MIN_CHARGE_MA)
            return fail(program, LITHIUM_INPUT_FAULT);
        if (!measurement->charge_cv_active)
            return fail(program, LITHIUM_VOLTAGE_CONTROL_FAULT);
        if (program->current_setpoint_ma > cap)
            program->current_setpoint_ma = cap;
        if (maximum > program->config.target_cell_mv + 20u)
            return fail(program, LITHIUM_OVERVOLTAGE);
        if (maximum >= program->config.target_cell_mv &&
            minimum + 20u < program->config.target_cell_mv)
            return fail(program, LITHIUM_CELL_SPREAD_FAULT);
        /* The independent voltage regulator performs CV taper. Reducing the
         * requested current here could falsely satisfy the end-current test.
         * Require measured low current while that regulator reports CV. */
        uint16_t finish_current = program->config.charge_current_ma / 10u;
        if (program->config.charge_current_ma == LITHIUM_LOW_CHARGE_MA)
            finish_current = LITHIUM_LOW_CHARGE_MA / 2u;
        else if (finish_current < 200u) finish_current = 200u;
        if (minimum + 20u >= program->config.target_cell_mv &&
            maximum <= program->config.target_cell_mv + 5u &&
            measurement->current_ma <= finish_current) {
            if (++program->transition_count >= 1000u) {
                if (program->config.mode == LITHIUM_STORAGE)
                    enter_settle(program, now_ms);
                else return finish(program);
            }
        } else program->transition_count = 0u;
        break;

    case LITHIUM_DISCHARGE_CC:
        cap = current_cap(program, measurement->pack_mv, true);
        if (cap < 100u) return fail(program, LITHIUM_BAD_CONFIG);
        if (program->current_setpoint_ma > cap)
            program->current_setpoint_ma = cap;
        else if (program->current_setpoint_ma + 10u <= cap)
            program->current_setpoint_ma += 10u;
        /* Stop on the first observed cell cutoff. The cell may rebound
         * above target once current is removed; VERIFY decides whether a
         * further discharge interval is needed. Waiting for repeated low
         * samples would keep drawing current below the requested cutoff. */
        if (minimum <= program->config.target_cell_mv) {
            program->phase = LITHIUM_DISCHARGE_VERIFY;
            program->direction = LITHIUM_OUTPUT_OFF;
            program->current_setpoint_ma = 0u;
            program->transition_count = 0u;
        }
        break;

    case LITHIUM_DISCHARGE_VERIFY:
        if (minimum > program->config.target_cell_mv + 20u) {
            enter_discharge(program);
        } else if (++program->transition_count > 100u) {
            if (program->config.mode == LITHIUM_STORAGE)
                enter_settle(program, now_ms);
            else return finish(program);
        }
        break;

    default:
        return fail(program, LITHIUM_BAD_CONFIG);
    }
    return output_of(program);
}
