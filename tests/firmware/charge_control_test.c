#include "charge_control.h"

#include <assert.h>
#include <stdio.h>

static ChargeControlFeedback frame(uint16_t voltage_mv,
                                    uint16_t current_ma)
{
    return (ChargeControlFeedback){
        .input_mv = 20000u,
        .pack_mv = voltage_mv,
        .cell_mv = voltage_mv,
        .current_ma = current_ma,
        .cell_valid = true,
        .current_is_charge = current_ma > 0u
    };
}

static ChargeControlDecision step(ChargeControlPolicy *p,
    const ChargeControlFeedback *feedback, uint32_t now_ms, uint16_t *control)
{
    ChargeControlDecision result = charge_control_policy_step(p, feedback, now_ms);
    if (result != CHARGE_CONTROL_CONTINUE) return result;
    const uint16_t charge_ma = feedback->current_is_charge ? feedback->current_ma : 0u;
    if (!charge_control_policy_adjust(p, charge_ma))
        return CHARGE_CONTROL_FAULT;
    *control = p->control;
    return CHARGE_CONTROL_CONTINUE;
}

static void check_charge_regressions(const InputVoltageGuard *input)
{
    ChargeControlPolicy policy;
    ChargeControlFeedback f = frame(4300u, 200u);
    f.cells = 4u;
    f.pack_mv = f.cell_sum_mv = 16450u;
    f.other_cell_mv = 4050u;
    charge_control_policy_start(&policy, LITHIUM_LIPO, false, 0u,
                                 4200u, 1000u, 48000u, true, input);
    assert(charge_control_cell_limit_mv(LITHIUM_LIPO, 4200u) == 4220u);
    assert(charge_control_policy_step(&policy, &f, 10u) == CHARGE_CONTROL_FAULT);
    assert(policy.fault == CHARGE_CONTROL_OVERVOLTAGE);

    charge_control_policy_start(&policy, LITHIUM_LIPO, false, 0u,
                                 4200u, 3000u, 48000u, true, input);
    policy.requested_ma = 3000u;
    charge_control_update_power_budget(&policy, 24000u, 16000u);
    assert(policy.requested_ma == 1500u && policy.target_current_ma == 3000u);
    charge_control_update_power_budget(&policy, 48000u, 16000u);
    assert(policy.requested_ma == 1500u && policy.available_power_mw == 48000u);

    charge_control_policy_start(&policy, LITHIUM_LIPO, false, 0u,
                                 4200u, 100u, 48000u, false, input);
    f = frame(16840u, 40u);
    f.cells = 4u;
    f.cell_valid = false;
    for (uint32_t time = 10u; time <= 120u; time += 10u)
        assert(charge_control_policy_step(&policy, &f, time) == CHARGE_CONTROL_CONTINUE);
    assert(policy.cv);
    /* A reading just beyond the allowed CV window cannot finish charging. */
    f.pack_mv = 16834u;
    for (uint32_t time = 130u; time <= 800u; time += 10u)
        assert(charge_control_policy_step(&policy, &f, time) == CHARGE_CONTROL_CONTINUE);
    assert(policy.cv_confirmations == 0u && !policy.low_current_timing);
    /* Digitisation within the window must not prevent completion. */
    for (uint32_t time = 810u; time <= 1300u; time += 10u) {
        f.pack_mv = time % 20u ? 16835u : 16840u;
        assert(charge_control_policy_step(&policy, &f, time) == CHARGE_CONTROL_CONTINUE);
    }
    assert(charge_control_policy_step(&policy, &f, 1310u) == CHARGE_CONTROL_DONE);
}

static void check_lithium_targets(const InputVoltageGuard *input)
{
    const struct {
        LithiumChemistry chemistry;
        uint16_t charge_mv, storage_mv, invalid_charge_mv;
    } cases[] = {
        {LITHIUM_LIPO, 4250u, 3800u, 4350u},
        {LITHIUM_LIFE, 3650u, 3300u, 4200u},
        {LITHIUM_LIHV, 4500u, 3900u, 4200u},
        {LITHIUM_NAION, 3450u, 3100u, 4200u}
    };
    for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const LithiumChemistry chemistry = cases[i].chemistry;
        for (unsigned storage = 0u; storage <= 1u; ++storage) {
            const uint16_t target = storage ? cases[i].storage_mv : cases[i].charge_mv;
            assert(charge_control_target_valid(chemistry, storage != 0u, target, 100u));
            assert(!charge_control_target_valid(chemistry, storage == 0u, target, 100u));
            ChargeControlFeedback f = frame(target - 30u, 0u);
            f.cells = 4u;
            f.other_cell_mv = f.cell_mv;
            f.pack_mv = f.cell_sum_mv = f.cell_mv * f.cells;
            assert(charge_control_preflight(&f, chemistry, storage != 0u, target,
                                            200u, input) == CHARGE_CONTROL_NO_FAULT);
            ChargeControlPolicy p;
            charge_control_policy_start(&p, chemistry, storage != 0u, 0u, target,
                                         200u, 22000u, true, input);
            f.current_ma = 140u;
            f.current_is_charge = true;
            f.cell_mv = target + 7u;
            f.other_cell_mv = target + 1u;
            f.pack_mv = f.cell_sum_mv = (target + 2u) * f.cells;
            ChargeControlDecision result = CHARGE_CONTROL_CONTINUE;
            for (uint32_t time = 10u; time <= 900u && result == CHARGE_CONTROL_CONTINUE;
                 time += 10u)
                result = charge_control_policy_step(&p, &f, time);
            assert(p.cv && result == CHARGE_CONTROL_DONE);
        }
        assert(!charge_control_target_valid(chemistry, false, cases[i].invalid_charge_mv, 100u));
    }
    ChargeControlFeedback f = frame(2300u, 0u);
    f.cell_valid = false;
    assert(charge_control_preflight(&f, LITHIUM_LIFE, false, 3650u, 100u, input) ==
           CHARGE_CONTROL_PACK);
}

static void check_connection_faults(const InputVoltageGuard *input)
{
    ChargeControlPolicy p;
    ChargeControlFeedback f = frame(4000u, 0u);
    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u,
                                 200u, 5000u, true, input);
    for (uint32_t t = 10u; t < 3000u; t += 10u)
        assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
    assert(charge_control_policy_step(&p, &f, 3000u) == CHARGE_CONTROL_FAULT);
    assert(p.fault == CHARGE_CONTROL_NO_CURRENT);

    for (unsigned cv = 0u; cv <= 1u; ++cv) {
        charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u,
                                     200u, 5000u, true, input);
        p.cv = cv != 0u;
        f = frame(cv ? 4106u : 4000u, 200u);
        assert(charge_control_policy_step(&p, &f, 10u) == CHARGE_CONTROL_CONTINUE);
        f.current_ma = 0u;
        f.current_is_charge = false;
        for (uint32_t t = 20u; t < 260u; t += 10u)
            assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
        assert(charge_control_policy_step(&p, &f, 260u) == CHARGE_CONTROL_FAULT);
        assert(p.fault == CHARGE_CONTROL_CONNECTION_BREAK);
    }

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u,
                                 200u, 5000u, true, input);
    f = frame(4000u, 100u);
    f.current_is_charge = false;
    f.current_is_discharge = true;
    for (uint32_t t = 10u; t < 80u; t += 10u)
        assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
    assert(charge_control_policy_step(&p, &f, 80u) == CHARGE_CONTROL_FAULT);
    assert(p.fault == CHARGE_CONTROL_WRONG_DIRECTION);
}

static void check_holding(const InputVoltageGuard *input)
{
    ChargeControlPolicy p;
    ChargeControlFeedback f = frame(4106u, 40u);
    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u,
                                 100u, 22000u, true, input);
    p.holding_enabled = true;
    p.cv = true;
    p.moved_mah = 15u;
    uint32_t now = 0u;
    for (unsigned i = 0u; i < 51u; ++i)
        assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
    assert(p.holding_phase == CHARGE_HOLDING_WAIT && p.requested_ma == 0u);
    assert(p.completion_mah == 15u && p.completion_elapsed_ms == now);

    f = frame(4079u, 0u);
    for (unsigned i = 0u; i < 11u; ++i)
        assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
    assert(p.holding_phase == CHARGE_HOLDING_WAIT);
    f.pack_mv = f.cell_mv = 4080u;
    assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
    assert(p.holding_checks == 0u);
    f.pack_mv = f.cell_mv = 4079u;
    for (unsigned i = 0u; i < 12u; ++i)
        assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
    assert(p.holding_phase == CHARGE_HOLDING_TOP_UP && p.requested_ma == 100u);
    assert(!charge_control_retarget(&p, 1000u));
    f = frame(4090u, 100u);
    for (unsigned i = 0u; i < 12u; ++i)
        assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
    assert(p.holding_phase == CHARGE_HOLDING_TOP_UP);
    f = frame(4091u, 100u);
    for (unsigned i = 0u; i < 11u; ++i)
        assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
    assert(p.holding_phase == CHARGE_HOLDING_TOP_UP);
    assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
    assert(p.holding_phase == CHARGE_HOLDING_WAIT && p.requested_ma == 0u);
    p.time_limit_ms = now + 10u;
    f = frame(4091u, 0u);
    assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_FAULT);
    assert(p.fault == CHARGE_CONTROL_TIME);

    for (unsigned taps = 0u; taps <= 1u; ++taps) {
        const uint16_t target_mv = 3800u;
        f = frame(target_mv + 6u, 100u);
        f.cells = 4u;
        f.cell_valid = taps != 0u;
        f.other_cell_mv = target_mv + 1u;
        f.pack_mv = f.cell_sum_mv = 4u * (taps ? target_mv + 3u : target_mv + 11u);
        charge_control_policy_start(&p, LITHIUM_LIION, true, 0u, target_mv,
                                     1000u, 22000u, f.cell_valid, input);
        p.holding_enabled = true;
        p.cv = true;
        now = 0u;
        for (unsigned i = 0u; i < 51u; ++i)
            assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
        assert(p.holding_phase == CHARGE_HOLDING_WAIT);
        f.current_ma = 0u;
        f.current_is_charge = false;
        f.cell_mv = 3798u;
        f.other_cell_mv = 3760u;
        f.cell_sum_mv = 15116u;
        /* With taps, OUT can remain above the restart threshold. */
        f.pack_mv = taps ? 15190u : 15116u;
        for (unsigned i = 0u; i < 12u; ++i)
            assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
        assert(p.holding_phase == CHARGE_HOLDING_TOP_UP && p.requested_ma == 200u);
        for (unsigned i = 0u; i < 40u; ++i)
            assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
        assert(p.requested_ma == 200u); /* The output is still settling at zero. */
        f.current_is_charge = true;
        f.current_ma = 200u;
        for (unsigned i = 0u; i < 80u; ++i)
            assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
        assert(p.requested_ma == 500u);
        p.available_power_mw = 2500u;
        assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
        assert(p.requested_ma == 2500000u / f.pack_mv);
        if (taps) {
            f.cell_mv = target_mv;
            assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_CONTINUE);
            assert(p.holding_phase == CHARGE_HOLDING_WAIT && p.requested_ma == 0u);
            f.cell_valid = false;
            assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_FAULT);
            assert(p.fault == CHARGE_CONTROL_CELL);
        } else {
            p.capacity_limit_mah = 1u;
            p.moved_mah = 1u;
            assert(charge_control_policy_step(&p, &f, now += 10u) == CHARGE_CONTROL_FAULT);
            assert(p.fault == CHARGE_CONTROL_CAPACITY);
        }
    }
}

int main(void)
{
    InputVoltageGuard input;
    assert(input_guard_start(&input, 20000u, 10000u, 0u));
    check_holding(&input);
    ChargeControlPolicy live;
    charge_control_policy_start(&live, LITHIUM_LIION, false, 10u, 4100u,
                                 1000u, 5000u, true, &input);
    live.moved_mah = 37u;
    live.cv_confirmations = 23u;
    live.requested_ma = 1000u;
    assert(!charge_control_retarget(&live, 550u));
    assert(charge_control_retarget(&live, 100u));
    assert(live.target_current_ma == 100u && live.cv_confirmations == 0u);
    assert(live.moved_mah == 37u && live.started_ms == 10u);
    ChargeControlFeedback live_frame = frame(4000u, 1000u);
    assert(charge_control_policy_step(&live, &live_frame, 20u) == CHARGE_CONTROL_CONTINUE);
    assert(live.requested_ma == 100u && charge_control_power_current_ma(&live, 4000u) == 1250u);
    check_lithium_targets(&input);
    check_connection_faults(&input);
    check_charge_regressions(&input);
    ChargeControlFeedback f = frame(4000u, 0u);
    assert(charge_control_target_valid(LITHIUM_LIION, false, 4100u, 200u));
    assert(charge_control_target_valid(LITHIUM_LIION, false, 4200u, 1000u));
    assert(charge_control_target_valid(LITHIUM_LIION, false, 4200u, 10000u));
    assert(charge_control_target_valid(LITHIUM_LIION, false, 4250u, 1000u));
    assert(charge_start_control(4041u, 15475u, false) == 386u);
    assert(charge_start_control(4000u, 20000u, false) == 295u);
    assert(charge_start_control(4000u, 20000u, true) == 281u);
    assert(charge_start_control(4000u, 0u, false) == 0u);
    assert(!charge_control_target_valid(LITHIUM_LIION, false, 4260u, 200u));
    assert(charge_control_target_valid(LITHIUM_LIION, false, 4100u, 100u));
    assert(!charge_control_target_valid(LITHIUM_LIION, false, 4100u, 50u));
    assert(!charge_control_target_valid(LITHIUM_LIION, false, 4100u, 250u));
    assert(!charge_control_target_valid(LITHIUM_LIION, false, 4100u, 10100u));
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4100u, 200u, &input) ==
           CHARGE_CONTROL_NO_FAULT);
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4250u, 1000u, &input) ==
           CHARGE_CONTROL_NO_FAULT);
    f = frame(4090u, 0u);
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4100u, 200u, &input) ==
           CHARGE_CONTROL_NO_FAULT);
    f = frame(4091u, 0u);
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4100u, 200u, &input) ==
           CHARGE_CONTROL_ALREADY_FULL);
    f = frame(4100u, 0u);
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4100u, 200u, &input) ==
           CHARGE_CONTROL_ALREADY_FULL);
    f.pack_mv = 3600u;
    f.cell_mv = 4601u;
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4100u, 200u, &input) ==
           CHARGE_CONTROL_TAP);
    f = frame(4000u, 31u);
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4100u, 200u, &input) ==
           CHARGE_CONTROL_OVERCURRENT);

    ChargeControlPolicy p;
    uint16_t control = 0u;
    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 100u, 5000u, true, &input);
    assert(p.requested_ma == 100u);
    p.control = 100u;
    assert(charge_control_policy_adjust(&p, 89u) && p.control == 101u);
    assert(charge_control_policy_adjust(&p, 100u) && p.control == 101u);
    assert(charge_control_policy_adjust(&p, 111u) && p.control == 100u);
    p.cv = true;
    f = frame(4106u, 90u);
    for (uint32_t time = 10u; time <= 620u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.requested_ma == 20u && p.cv_confirmations == 0u);
    f.current_ma = 48u;
    for (uint32_t time = 630u; time <= 1120u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE);
    assert(charge_control_policy_step(&p, &f, 1130u) == CHARGE_CONTROL_DONE);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 200u, 5000u, true, &input);
    f = frame(4000u, 189u);
    assert(step(&p, &f, 10u, &control) ==
           CHARGE_CONTROL_CONTINUE);
    assert(control == 31u);
    f.current_ma = 190u;
    assert(step(&p, &f, 20u, &control) ==
           CHARGE_CONTROL_CONTINUE);
    assert(control == 31u);
    f.current_ma = 250u;
    assert(step(&p, &f, 30u, &control) ==
           CHARGE_CONTROL_CONTINUE);
    assert(control == 31u);
    f.current_ma = 251u;
    assert(step(&p, &f, 40u, &control) ==
           CHARGE_CONTROL_CONTINUE);
    assert(control == 30u);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4200u, 1000u, 5000u, true, &input);
    f = frame(4000u, 200u);
    for (uint32_t time = 10u; time <= 110u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE && p.requested_ma == 200u);
    assert(charge_control_policy_step(&p, &f, 120u) ==
           CHARGE_CONTROL_CONTINUE && p.requested_ma == 205u);
    for (uint32_t time = 130u; time <= 2000u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.requested_ma == 990u);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4200u, 10000u, 5000u, true, &input);
    for (uint32_t time = 10u; time <= 2500u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.requested_ma == 1240u);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4200u, 10000u, 50000u, true, &input);
    for (uint32_t time = 10u; time <= 21000u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.requested_ma == 9990u);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4250u, 1000u, 5000u, true, &input);
    p.requested_ma = 550u;
    f = frame(4090u, 550u);
    f.pack_mv = 4267u;
    for (uint32_t time = 10u; time <= 120u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.cv && p.requested_ma == 550u);
    f.pack_mv = 4440u;
    for (uint32_t time = 130u; time <= 1300u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.requested_ma == 1000u);
    f.cell_mv = 4261u;
    assert(charge_control_policy_step(&p, &f, 1310u) ==
           CHARGE_CONTROL_CONTINUE && p.requested_ma == 980u);
    f.pack_mv = 4701u;
    assert(charge_control_policy_step(&p, &f, 1320u) ==
           CHARGE_CONTROL_FAULT && p.fault == CHARGE_CONTROL_OVERVOLTAGE);
    f.pack_mv = 4440u;
    f.cell_valid = false;
    assert(charge_control_policy_step(&p, &f, 1320u) ==
           CHARGE_CONTROL_FAULT && p.fault == CHARGE_CONTROL_CELL);

    f = frame(4090u, 0u);
    f.cell_valid = false;
    f.cell_mv = 0u;
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4250u, 1000u, &input) ==
           CHARGE_CONTROL_NO_FAULT);
    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4250u, 1000u, 5000u, false, &input);
    p.requested_ma = 550u;
    f.pack_mv = 4266u;
    for (uint32_t time = 10u; time <= 120u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.cv && p.requested_ma == 530u);
    f.pack_mv = 4281u;
    assert(charge_control_policy_step(&p, &f, 130u) ==
           CHARGE_CONTROL_FAULT && p.fault == CHARGE_CONTROL_OVERVOLTAGE);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4250u, 1000u, 5000u, true, &input);
    f = frame(4240u, 1000u);
    assert(charge_control_policy_step(&p, &f, 10u) ==
           CHARGE_CONTROL_CONTINUE);
    f.cell_mv = 4271u;
    assert(charge_control_policy_step(&p, &f, 20u) ==
           CHARGE_CONTROL_FAULT && p.fault == CHARGE_CONTROL_OVERVOLTAGE);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 200u, 5000u, true, &input);
    f = frame(4000u, 4692u);
    f.current_is_charge = false;
    f.current_is_discharge = true;
    assert(step(&p, &f, 10u, &control) ==
           CHARGE_CONTROL_CONTINUE);
    assert(control == 31u && p.moved_mah == 0u);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 200u, 5000u, true, &input);
    f = frame(4000u, 200u);
    assert(step(&p, &f, 10u, &control) ==
           CHARGE_CONTROL_CONTINUE);
    f.pack_mv = 4108u;
    f.cell_mv = 4054u;
    for (uint32_t time = 20u; time <= 120u; time += 10u) {
        assert(step(&p, &f, time, &control) == CHARGE_CONTROL_CONTINUE);
        assert(!p.cv && p.requested_ma == 200u);
    }
    assert(step(&p, &f, 130u, &control) == CHARGE_CONTROL_CONTINUE);
    assert(p.cv && p.requested_ma == 200u && !p.cv_confirmations);
    f = frame(4101u, 275u);
    for (uint32_t time = 140u; time <= 630u; time += 10u)
        assert(step(&p, &f, time, &control) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.cv && p.cv_confirmations == 50u);
    assert(step(&p, &f, 640u, &control) ==
           CHARGE_CONTROL_DONE);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 200u, 5000u, false, &input);
    p.cv = true;
    f = frame(4100u, 200u);
    f.cell_valid = false;
    f.cell_mv = 0u;
    for (uint32_t time = 10u; time <= 60000u; time += 10u)
        assert(charge_control_policy_step(&p, &f, time) == CHARGE_CONTROL_CONTINUE);
    assert(charge_control_policy_step(&p, &f, 60010u) == CHARGE_CONTROL_DONE);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 1000u, 5000u, true, &input);
    p.time_limit_ms = 60000u;
    p.last_sample_ms = 59980u;
    f = frame(4000u, 1000u);
    assert(charge_control_policy_step(&p, &f, 59990u) == CHARGE_CONTROL_CONTINUE);
    assert(charge_control_policy_step(&p, &f, 60000u) == CHARGE_CONTROL_FAULT);
    assert(p.fault == CHARGE_CONTROL_TIME);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 1000u, 5000u, true, &input);
    p.capacity_limit_mah = 100u;
    p.moved_mah = 99u;
    p.last_charge_ma = 1000u;
    p.capacity_remainder_ma_ms = 3590000u;
    assert(charge_control_policy_step(&p, &f, 10u) == CHARGE_CONTROL_FAULT);
    assert(p.fault == CHARGE_CONTROL_CAPACITY && p.moved_mah == 100u);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 200u, 5000u, true, &input);
    f = frame(4000u, 200u);
    for (uint32_t time = 10u; time <= 18010u; time += 10u)
        assert(step(&p, &f, time, &control) ==
               CHARGE_CONTROL_CONTINUE);
    assert(p.moved_mah == 1u);
    f.pack_mv = 4131u;
    f.cell_mv = 4131u;
    assert(step(&p, &f, 18020u, &control) ==
           CHARGE_CONTROL_FAULT);
    assert(p.fault == CHARGE_CONTROL_OVERVOLTAGE);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 200u, 5000u, true, &input);
    f = frame(4000u, 200u);
    f.input_mv = 17000u;
    assert(step(&p, &f, 10u, &control) ==
           CHARGE_CONTROL_CONTINUE);
    f.input_mv = 15999u;
    assert(step(&p, &f, 20u, &control) ==
           CHARGE_CONTROL_FAULT);
    assert(p.fault == CHARGE_CONTROL_INPUT);

    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 200u, 5000u, true, &input);
    f = frame(4000u, 200u);
    assert(step(&p, &f, 40u, &control) ==
           CHARGE_CONTROL_FAULT);
    assert(p.fault == CHARGE_CONTROL_STALE);
    assert(input_guard_start(&input, 15615u, 10000u, 0u));
    f = frame(4000u, 0u);
    f.input_mv = 15615u;
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4100u, 200u, &input) ==
           CHARGE_CONTROL_NO_FAULT);
    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4100u, 200u, 5000u, true, &input);
    f.input_mv = 15475u;
    assert(input_guard_sample(&input, f.input_mv, 10u));
    assert(step(&p, &f, 10u, &control) ==
           CHARGE_CONTROL_CONTINUE);
    f.input_mv = 11614u;
    assert(step(&p, &f, 20u, &control) ==
           CHARGE_CONTROL_FAULT && p.fault == CHARGE_CONTROL_INPUT);
    assert(input_guard_start(&input, 20000u, 10000u, 0u));
    for (uint8_t cells = 2u; cells <= 6u; ++cells) {
        f = frame(4000u, 0u);
        f.cells = cells;
        f.other_cell_mv = 3800u;
        f.cell_sum_mv = (uint16_t)(3900u * cells);
        f.pack_mv = f.cell_sum_mv + 300u;
        assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4200u, 200u, &input) ==
               CHARGE_CONTROL_NO_FAULT);
        f.cell_valid = false;
        assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4200u, 200u, &input) ==
               CHARGE_CONTROL_NO_FAULT);
        f.cell_valid = true;
        f.other_cell_mv = 4160u;
        f.cell_mv = 4216u;
        f.cell_sum_mv = (uint16_t)(4190u * cells);
        f.pack_mv = f.cell_sum_mv + 200u;
        f.current_ma = 140u;
        f.current_is_charge = true;
        charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4200u, 200u, 22000u, true, &input);
        for (uint32_t t = 10u; t <= 200u; t += 10u)
            assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
        assert(p.cv && !p.balance_only && p.cv_confirmations == 0u);
        f.other_cell_mv = 4201u;
        for (uint32_t t = 210u; t <= 710u; t += 10u)
            assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
        assert(p.balance_only);
        f.cell_mv = 4208u;
        f.current_ma = 0u;
        for (uint32_t t = 720u; t <= 1210u; t += 10u)
            assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
        assert(charge_control_policy_step(&p, &f, 1220u) == CHARGE_CONTROL_DONE);
    }
    f = frame(4000u, 0u);
    f.cells = 4u;
    f.cell_valid = false;
    f.pack_mv = 16000u;
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4200u, 1000u, &input) ==
           CHARGE_CONTROL_NO_FAULT);
    f.pack_mv = 16720u;
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4200u, 1000u, &input) ==
           CHARGE_CONTROL_NO_FAULT);
    ++f.pack_mv;
    assert(charge_control_preflight(&f, LITHIUM_LIION, false, 4200u, 1000u, &input) ==
           CHARGE_CONTROL_ALREADY_FULL);
    charge_control_policy_start(&p, LITHIUM_LIION, false, 0u, 4200u, 1000u, 22000u, false, &input);
    f.current_is_charge = true;
    f.current_ma = 500u;
    f.pack_mv = 16840u;
    for (uint32_t t = 10u; t <= 200u; t += 10u)
        assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
    assert(!p.cv);
    f.pack_mv = 16841u;
    for (uint32_t t = 210u; t <= 400u; t += 10u)
        assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
    assert(p.cv && !p.balance_only);
    f.current_ma = 180u;
    for (uint32_t t = 410u; t <= 900u; t += 10u)
        assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
    assert(charge_control_policy_step(&p, &f, 910u) == CHARGE_CONTROL_DONE);
    assert(!p.balance_only);
    assert(charge_seed_for_voltage(8000u, 15624u, false, &control) == DC_PWM_FORWARD);
    assert(control == charge_start_control(8000u, 15624u, false));
    assert(charge_seed_for_voltage(24000u, 15624u, false, &control) == DC_PWM_REVERSE);
    assert(control > 30u && control < 1409u);
    f = frame(3750u, 0u);
    assert(charge_control_preflight(&f, LITHIUM_LIION, true, 3800u, 2000u, &input) ==
           CHARGE_CONTROL_NO_FAULT);
    charge_control_policy_start(&p, LITHIUM_LIION, true, 0u, 3800u, 2000u, 22000u, true, &input);
    assert(p.storage_finish_ma == 400u);
    p.cv = true;
    f = frame(3804u, 350u);
    for (uint32_t t = 10u; t <= 500u; t += 10u)
        assert(charge_control_policy_step(&p, &f, t) == CHARGE_CONTROL_CONTINUE);
    assert(charge_control_policy_step(&p, &f, 510u) == CHARGE_CONTROL_DONE);
    puts("emulator charge policy: OK");
    return 0;
}
