#include "discharge_control.h"

#include <assert.h>
#include <stdio.h>

static DischargeControlFeedback sample(uint16_t current_ma)
{
    return (DischargeControlFeedback){
        .input_mv = 20000u, .pack_mv = 4000u, .cell_mv = 4000u,
        .current_ma = current_ma, .cell_valid = true, .current_is_discharge = true
    };
}

static void check_shared_lithium_ranges(void)
{
    const struct {
        DischargeChemistry chemistry;
        uint16_t target_min, target_max, floor_mv, ceiling_mv, normal_mv;
    } cases[] = {
        {DISCHARGE_CONTROL_LIPO, 3000u, 3400u, 2600u, 4270u, 4000u},
        {DISCHARGE_CONTROL_LIION, 2900u, 3300u, 2400u, 4250u, 4000u},
        {DISCHARGE_CONTROL_LIFE, 2600u, 3000u, 1800u, 3700u, 3200u},
        {DISCHARGE_CONTROL_LIHV, 3100u, 3500u, 2700u, 4500u, 4000u},
        {DISCHARGE_CONTROL_NIMH, 600u, 1000u, 300u, 2000u, 1200u},
        {DISCHARGE_CONTROL_NICD, 600u, 1000u, 300u, 2000u, 1200u},
        {DISCHARGE_CONTROL_PB, 1800u, 2000u, 1500u, 3000u, 2400u},
        {DISCHARGE_CONTROL_NAION, 1500u, 3000u, 1400u, 4000u, 3300u}
    };
    for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        DischargeChemistry chemistry = cases[i].chemistry;
        assert(discharge_control_target_cell_valid(
            chemistry, cases[i].target_min));
        assert(discharge_control_target_cell_valid(
            chemistry, cases[i].target_max));
        assert(!discharge_control_target_cell_valid(
            chemistry, cases[i].target_min - 50u));
        assert(!discharge_control_target_cell_valid(
            chemistry, cases[i].target_max + 100u));
        DischargeControlFeedback feedback = sample(0u);
        feedback.pack_mv = cases[i].normal_mv;
        feedback.cell_mv = cases[i].normal_mv;
        assert(discharge_control_preflight_reason_for(
            &feedback, chemistry) == DISCHARGE_PREFLIGHT_OK);
        feedback.pack_mv = cases[i].floor_mv - 1u;
        assert(discharge_control_preflight_reason_for(
            &feedback, chemistry) == DISCHARGE_PREFLIGHT_PACK);
        feedback.pack_mv = cases[i].normal_mv;
        feedback.cell_mv = cases[i].ceiling_mv + 1u;
        assert(discharge_control_preflight_reason_for(
            &feedback, chemistry) == DISCHARGE_PREFLIGHT_CELL);
        feedback = sample(100u);
        feedback.pack_mv = cases[i].normal_mv;
        feedback.cell_mv = cases[i].normal_mv;
        DischargeControlPolicy policy;
        uint16_t control = 0u;
        discharge_control_policy_start_for(&policy, 0u, 100u,
            cases[i].target_min, chemistry, true);
        assert(discharge_control_policy_step(&policy, &feedback, 10u,
            &control) == DISCHARGE_CONTROL_CONTINUE);
    }
    assert(!discharge_control_target_cell_valid(
        DISCHARGE_CONTROL_CHEMISTRY_COUNT, 3200u));

    DischargeControlFeedback feedback = sample(100u);
    feedback.cells = 2u;
    feedback.cell_mv = 1501u;
    feedback.other_cell_mv = 2200u;
    feedback.pack_mv = feedback.cell_sum_mv = 3701u;
    DischargeControlPolicy policy;
    uint16_t control = 0u;
    discharge_control_policy_start_for(&policy, 0u, 100u, 1500u,
                                        DISCHARGE_CONTROL_NAION, true);
    assert(discharge_control_policy_step(&policy, &feedback, 10u, &control) ==
           DISCHARGE_CONTROL_CONTINUE);
    feedback.cell_mv = 1500u;
    feedback.pack_mv = feedback.cell_sum_mv = 3700u;
    assert(discharge_control_policy_step(&policy, &feedback, 20u, &control) ==
           DISCHARGE_CONTROL_DONE);
    feedback.cell_valid = false;
    feedback.current_ma = 0u;
    assert(discharge_control_rest_reason_for(&feedback,
        DISCHARGE_CONTROL_NAION, true) == DISCHARGE_PREFLIGHT_CELL);
}

static void check_nickel_pack_only(void)
{
    DischargeControlFeedback feedback = sample(0u);
    feedback.cells = 15u;
    feedback.cell_valid = false;
    feedback.cell_mv = 0u;
    feedback.pack_mv = 18000u;
    assert(discharge_control_rest_reason_for(&feedback,
           DISCHARGE_CONTROL_NIMH, true) == DISCHARGE_PREFLIGHT_OK);
    feedback.current_ma = 100u;
    DischargeControlPolicy policy;
    uint16_t control = 0u;
    discharge_control_policy_start_for(&policy, 0u, 100u, 900u,
                                        DISCHARGE_CONTROL_NIMH, false);
    assert(discharge_control_policy_step(&policy, &feedback, 10u,
                                          &control) == DISCHARGE_CONTROL_CONTINUE);
    feedback.pack_mv = 13000u;
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
                                          &control) == DISCHARGE_CONTROL_CONTINUE);
}

static void check_input_voltage_limits(void)
{
    InputVoltageGuard input;
    assert(!input_guard_start(&input, 9999u, 10000u, 10u));
    assert(!input_guard_start(&input, 28001u, 10000u, 10u));
    assert(!input_guard_start(&input, 15624u, 16000u, 10u));
    assert(input_guard_start(&input, 15624u, 10000u, 10u));
    assert(input_guard_allowed(&input, 11624u));
    assert(!input_guard_allowed(&input, 11623u));
    assert(input_guard_sample(&input, 19624u, 20u));
    assert(!input_guard_allowed(&input, 23625u));
    assert(input_guard_sample(&input, 15500u, 30u));
    assert(input_guard_sample(&input, 15300u, 20010u));
    assert(input.reference_mv == 15300u);
    assert(input_guard_sample(&input, 14000u, 30010u));
    assert(!input_guard_sample(&input, 14000u, 40010u));
    assert(input_guard_start(&input, 28000u, 10000u, 0u));
    assert(input_guard_allowed(&input, 30000u));
    assert(!input_guard_allowed(&input, 30001u));
}

static void check_live_discharge(void)
{
    DischargeControlPolicy p;
    discharge_control_policy_start(&p, 0u, 1000u, 3200u);
    p.startup_request_pending = false;
    p.requested_ma = 1000u;
    p.live_target_ma = 500u;
    p.control = 100u;
    DischargeControlFeedback f = sample(1000u);
    uint16_t pwm = 0u;
    assert(discharge_control_policy_step(&p, &f, 10u, &pwm) ==
           DISCHARGE_CONTROL_CONTINUE);
    assert(p.requested_ma == 975u && pwm == 99u);
    f.current_ma = 950u;
    assert(discharge_control_policy_step(&p, &f, 20u, &pwm) ==
           DISCHARGE_CONTROL_CONTINUE);
    assert(p.requested_ma == 925u);
    p.live_target_ma = 1000u;
    f.current_ma = 900u;
    assert(discharge_control_policy_step(&p, &f, 30u, &pwm) ==
           DISCHARGE_CONTROL_CONTINUE);
    assert(p.requested_ma == 1000u && p.started_ms == 0u);
    assert(discharge_control_power_current_ma(20000u) == 500u);
}

static void check_storage_discharge(void)
{
    DischargeControlPolicy policy;
    uint16_t control = 0u;
    assert(discharge_control_program_target_valid(DISCHARGE_CONTROL_LIION,
                                                   3800u, true));
    assert(!discharge_control_program_target_valid(DISCHARGE_CONTROL_LIION,
                                                    3800u, false));
    assert(discharge_control_program_target_valid(DISCHARGE_CONTROL_LIPO,
                                                   3800u, true));
    assert(!discharge_control_program_target_valid(DISCHARGE_CONTROL_LIFE,
                                                    3800u, true));
    discharge_control_policy_start(&policy, 0u, 200u, 3800u);
    policy.storage = true;
    policy.finishing = true;
    policy.finish_checks = 100u;
    DischargeControlFeedback feedback = sample(100u);
    feedback.pack_mv = feedback.cell_mv = 3801u;
    assert(discharge_control_policy_step(&policy, &feedback, 10u, &control) ==
           DISCHARGE_CONTROL_DONE);

    discharge_control_policy_start(&policy, 0u, 200u, 3800u);
    policy.storage = true;
    policy.finishing = true;
    policy.finish_checks = 100u;
    policy.last_sample_ms = 5000u;
    feedback.cells = 2u;
    feedback.cell_mv = 3780u;
    feedback.other_cell_mv = 3820u;
    feedback.pack_mv = feedback.cell_sum_mv = 7600u;
    assert(discharge_control_policy_step(&policy, &feedback, 5010u, &control) ==
           DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_STORAGE_SPREAD);
}

static void check_voltage_feedback_at_one_amp(void)
{
    for (unsigned balancer = 0u; balancer <= 1u; ++balancer) {
        DischargeControlPolicy policy;
        uint16_t control = 0u;
        DischargeControlFeedback feedback = sample(0u);
        feedback.cell_valid = balancer != 0u;
        if (!balancer) feedback.cell_mv = 0u;
        assert(discharge_control_preflight(&feedback));
        discharge_control_policy_start_for(&policy, 0u, 1000u, 3200u,
                                            DISCHARGE_CONTROL_LIION,
                                            feedback.cell_valid);
        feedback.current_ma = 100u;
        assert(discharge_control_policy_step(&policy, &feedback, 10u,
            &control) == DISCHARGE_CONTROL_CONTINUE);
        feedback.current_ma = 1000u;
        feedback.pack_mv = balancer ? 3180u : 3195u;
        if (balancer) feedback.cell_mv = 3350u;
        for (uint32_t time = 20u; time <= 80u; time += 10u)
            assert(discharge_control_policy_step(&policy, &feedback, time,
                &control) == DISCHARGE_CONTROL_CONTINUE);
        assert(!policy.finishing && policy.requested_ma == 1000u);

        if (balancer) feedback.cell_mv = 3199u;
        else feedback.pack_mv = 3194u;
        for (uint32_t time = 90u; time <= 140u; time += 10u)
            assert(discharge_control_policy_step(&policy, &feedback, time,
                &control) == DISCHARGE_CONTROL_CONTINUE);
        assert(policy.finishing && policy.requested_ma == 980u);
        assert(policy.finish_checks == 0u);

        DischargeControlDecision result = DISCHARGE_CONTROL_CONTINUE;
        for (uint32_t time = 150u; time <= 1800u; time += 10u) {
            feedback.current_ma = policy.requested_ma;
            result = discharge_control_policy_step(&policy, &feedback, time, &control);
            if (result != DISCHARGE_CONTROL_CONTINUE) break;
        }
        assert(result == DISCHARGE_CONTROL_DONE && feedback.current_ma < 200u);
    }
}

static void check_multicell_pack_discharge(void)
{
    for (uint8_t cells = 2u; cells <= 6u; ++cells) {
        DischargeControlFeedback feedback = sample(0u);
        feedback.cells = cells;
        feedback.cell_valid = false;
        feedback.cell_mv = 0u;
        feedback.pack_mv = 3200u * cells;
        assert(discharge_control_rest_reason_for(&feedback,
            DISCHARGE_CONTROL_LIION, true) == DISCHARGE_PREFLIGHT_OK);
        assert(discharge_control_rest_reason(&feedback,
            DISCHARGE_CONTROL_LIION) == DISCHARGE_PREFLIGHT_CELL);

        DischargeControlPolicy policy;
        uint16_t control;
        discharge_control_policy_start_for(&policy, 0u, 400u, 3200u,
                                            DISCHARGE_CONTROL_LIION, false);
        feedback.current_ma = 100u;
        assert(discharge_control_policy_step(&policy, &feedback, 10u, &control) ==
               DISCHARGE_CONTROL_CONTINUE);
        feedback.current_ma = 400u;
        for (uint32_t time = 20u; time <= 80u; time += 10u)
            assert(discharge_control_policy_step(&policy, &feedback, time, &control) ==
                   DISCHARGE_CONTROL_CONTINUE);
        assert(!policy.finishing && policy.requested_ma == 400u);

        --feedback.pack_mv;
        for (uint32_t time = 90u; time <= 140u; time += 10u)
            assert(discharge_control_policy_step(&policy, &feedback, time, &control) ==
                   DISCHARGE_CONTROL_CONTINUE);
        assert(policy.finishing && policy.requested_ma == 380u);
        for (uint32_t time = 150u; time < 5000u; time += 10u) {
            feedback.current_ma = policy.requested_ma;
            assert(discharge_control_policy_step(&policy, &feedback, time, &control) ==
                   DISCHARGE_CONTROL_CONTINUE);
        }
        assert(policy.finish_checks == 0u);
        feedback.pack_mv = 3210u * cells + 1u;
        for (uint32_t time = 5000u; time <= 5020u; time += 10u)
            assert(discharge_control_policy_step(&policy, &feedback, time, &control) ==
                   DISCHARGE_CONTROL_CONTINUE);
        assert(policy.finish_checks == 0u);
        --feedback.pack_mv;
        for (uint32_t time = 5030u; time < 6030u; time += 10u)
            assert(discharge_control_policy_step(&policy, &feedback, time, &control) ==
                   DISCHARGE_CONTROL_CONTINUE);
        assert(discharge_control_policy_step(&policy, &feedback, 6030u, &control) ==
               DISCHARGE_CONTROL_DONE);

        feedback.cell_valid = true;
        assert(discharge_control_policy_step(&policy, &feedback, 6040u, &control) ==
               DISCHARGE_CONTROL_FAULT && policy.fault == DISCHARGE_CONTROL_FAULT_CELL);
    }
}

static void check_lithium_pack_and_storage(void)
{
    const struct {
        DischargeChemistry chemistry;
        uint16_t full_mv, cutoff_mv, storage_mv;
    } cases[] = {
        {DISCHARGE_CONTROL_LIPO, 4250u, 3300u, 3800u},
        {DISCHARGE_CONTROL_LIFE, 3700u, 2900u, 3300u},
        {DISCHARGE_CONTROL_LIHV, 4500u, 3400u, 3900u}
    };
    for (unsigned i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        const DischargeChemistry chemistry = cases[i].chemistry;
        const uint16_t full_mv = cases[i].full_mv;
        const uint16_t storage_mv = cases[i].storage_mv;
        DischargeControlFeedback f = sample(0u);
        f.cells = 6u;
        f.pack_mv = full_mv * f.cells;
        f.cell_valid = false;
        assert(discharge_control_rest_reason_for(&f, chemistry, true) ==
               DISCHARGE_PREFLIGHT_OK);
        DischargeControlPolicy p;
        uint16_t control = 0u;
        discharge_control_policy_start_for(&p, 0u, 300u, cases[i].cutoff_mv,
                                            chemistry, false);
        f.current_ma = 100u;
        assert(discharge_control_policy_step(&p, &f, 10u, &control) ==
               DISCHARGE_CONTROL_CONTINUE);

        assert(discharge_control_program_target_valid(chemistry, storage_mv, true));
        discharge_control_policy_start_for(&p, 0u, 300u, storage_mv, chemistry, true);
        p.storage = true;
        p.finishing = true;
        p.finish_checks = 100u;
        p.last_sample_ms = 5000u;
        f.cell_valid = true;
        f.cell_mv = storage_mv;
        f.other_cell_mv = storage_mv + 5u;
        f.pack_mv = f.cell_sum_mv = (storage_mv + 2u) * f.cells;
        assert(discharge_control_policy_step(&p, &f, 5010u, &control) ==
               DISCHARGE_CONTROL_DONE);
    }
}

int main(void)
{
    check_live_discharge();
    check_input_voltage_limits();
    check_shared_lithium_ranges();
    check_nickel_pack_only();
    check_voltage_feedback_at_one_amp();
    check_multicell_pack_discharge();
    check_lithium_pack_and_storage();
    check_storage_discharge();
    DischargeControlPolicy ir_policy;
    uint16_t ir_control = 0u;
    DischargeControlFeedback ir_feedback = sample(0u);
    discharge_control_policy_start_for(&ir_policy, 0u, 2000u, 4250u,
                                        DISCHARGE_CONTROL_LIION, true);
    ir_policy.measuring_ir = true;
    assert(discharge_control_policy_step(&ir_policy, &ir_feedback, 10u,
               &ir_control) == DISCHARGE_CONTROL_CONTINUE);
    assert(ir_policy.requested_ma == 2000u && !ir_policy.finishing);
    ir_feedback.cells = 4u;
    ir_feedback.pack_mv = 16000u;
    ir_feedback.cell_valid = false;
    assert(discharge_control_rest_reason(&ir_feedback, DISCHARGE_CONTROL_LIION) ==
           DISCHARGE_PREFLIGHT_CELL);
    assert(discharge_control_rest_reason_for(&ir_feedback,
               DISCHARGE_CONTROL_LIION, true) == DISCHARGE_PREFLIGHT_OK);
    discharge_control_policy_start_for(&ir_policy, 0u, 2000u, 4250u,
                                        DISCHARGE_CONTROL_LIION, false);
    ir_policy.measuring_ir = true;
    assert(discharge_control_policy_step(&ir_policy, &ir_feedback, 10u,
               &ir_control) == DISCHARGE_CONTROL_CONTINUE);
    assert(ir_policy.requested_ma == 2000u && !ir_policy.finishing);
    ir_feedback.current_is_discharge = true;
    ir_feedback.current_ma = 2050u;
    const uint16_t previous_ir_control = ir_control;
    assert(discharge_control_policy_step(&ir_policy, &ir_feedback, 20u,
               &ir_control) == DISCHARGE_CONTROL_CONTINUE);
    assert(ir_control == previous_ir_control);
    ir_feedback.current_ma = 2069u;
    assert(discharge_control_policy_step(&ir_policy, &ir_feedback, 30u,
               &ir_control) == DISCHARGE_CONTROL_CONTINUE);
    assert(ir_control + 1u == previous_ir_control && ir_policy.requested_ma == 2000u);
    ir_feedback.current_ma = 2000u;
    assert(discharge_control_policy_step(&ir_policy, &ir_feedback, 40u,
               &ir_control) == DISCHARGE_CONTROL_CONTINUE);
    assert(ir_control + 1u == previous_ir_control);
    DischargeControlFeedback feedback = sample(0u);
    assert(discharge_control_preflight(&feedback));
    feedback.input_mv = 15624u;
    assert(discharge_control_preflight(&feedback));
    feedback.input_mv = 5000u;
    assert(!discharge_control_preflight(&feedback));
    assert(discharge_control_preflight_reason(&feedback) ==
           DISCHARGE_PREFLIGHT_INPUT);
    feedback = sample(0u);
    feedback.cell_mv = 3800u;
    assert(discharge_control_preflight(&feedback));
    feedback.cell_mv = 4200u;
    feedback.pack_mv = 3800u;
    assert(discharge_control_preflight(&feedback));
    feedback.cell_mv = 4300u;
    assert(discharge_control_preflight_reason(&feedback) ==
           DISCHARGE_PREFLIGHT_CELL);
    feedback = sample(0u);
    feedback.pack_mv = 3700u;
    feedback.cell_mv = 3700u;
    assert(discharge_control_preflight(&feedback));
    feedback.pack_mv = 2399u;
    assert(discharge_control_preflight_reason(&feedback) ==
           DISCHARGE_PREFLIGHT_PACK);

    DischargeControlPolicy policy;
    uint16_t control = 0u;
    discharge_control_policy_start(&policy, 100u, 100u, 3200u);
    feedback = sample(100u);
    for (uint32_t time = 120u; time < 2100u; time += 20u)
        assert(discharge_control_policy_step(&policy, &feedback, time,
                   &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == DISCHARGE_CONTROL_INITIAL_CONTROL);
    assert(discharge_control_policy_step(&policy, &feedback, 2100u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    for (uint32_t time = 2120u; time < 100000u; time += 20u)
        assert(discharge_control_policy_step(&policy, &feedback, time,
                   &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(discharge_control_policy_step(&policy, &feedback, 100000u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    feedback.current_ma = 151u;
    assert(discharge_control_policy_step(&policy, &feedback, 100020u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_OVERCURRENT);

    discharge_control_policy_start(&policy, 0u, 100u, 3200u);
    feedback = sample(100u);
    for (uint32_t time = 10u; time <= 36000u; time += 10u)
        assert(discharge_control_policy_step(&policy, &feedback, time,
                   &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(policy.moved_mah == 0u);
    assert(discharge_control_policy_step(&policy, &feedback, 36010u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(policy.moved_mah == 1u);
    feedback = sample(0u);
    for (uint32_t time = 36020u; time <= 36100u; time += 10u)
        assert(discharge_control_policy_step(&policy, &feedback, time,
                   &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(policy.moved_mah == 1u);

    discharge_control_policy_start(&policy, 0u, 100u, 3200u);
    feedback = sample(0u);
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 51u);
    feedback = sample(130u);
    assert(discharge_control_policy_step(&policy, &feedback, 40u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 50u);
    feedback = sample(151u);
    assert(discharge_control_policy_step(&policy, &feedback, 60u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_OVERCURRENT);

    discharge_control_policy_start(&policy, 0u, 100u, 3200u);
    feedback = sample(25u);
    feedback.current_is_discharge = false;
    feedback.current_is_charge = true;
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 0u && policy.wrong_direction_ms == 20u);
    for (uint32_t time = 40u; time < 100u; time += 20u)
        assert(discharge_control_policy_step(&policy, &feedback, time,
                   &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(discharge_control_policy_step(&policy, &feedback, 100u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_WRONG_DIRECTION);
    discharge_control_policy_start(&policy, 0u, 100u, 3200u);
    feedback = sample(150u);
    feedback.current_is_discharge = false;
    feedback.current_is_charge = true;
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_WRONG_DIRECTION);
    discharge_control_policy_start(&policy, 0u, 100u, 3200u);
    feedback = sample(60u);
    feedback.current_is_discharge = false;
    feedback.current_is_charge = true;
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    feedback = sample(100u);
    assert(discharge_control_policy_step(&policy, &feedback, 40u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 50u && policy.wrong_direction_ms == 0u &&
           policy.current_seen);
    discharge_control_policy_start(&policy, 0u, 100u, 3200u);
    feedback = sample(60u);
    for (uint32_t time = 10u; time <= 800u; time += 10u)
        assert(discharge_control_policy_step(&policy, &feedback, time,
                   &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == DISCHARGE_CONTROL_MAX_CONTROL);
    assert(discharge_control_policy_step(&policy, &feedback, 810u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_SATURATED);
    discharge_control_policy_start(&policy, 0u, 100u, 3200u);
    feedback = sample(100u);
    assert(discharge_control_policy_step(&policy, &feedback, 36u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_STALE_SAMPLE);
    discharge_control_policy_start(&policy, 0u, 1000u, 3200u);
    policy.time_limit_ms = 60000u;
    policy.last_sample_ms = 59980u;
    feedback = sample(100u);
    assert(discharge_control_policy_step(&policy, &feedback, 59990u,
              &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(discharge_control_policy_step(&policy, &feedback, 60000u,
              &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_TIME);

    discharge_control_policy_start(&policy, 0u, 1000u, 3200u);
    policy.capacity_limit_mah = 100u;
    policy.moved_mah = 99u;
    policy.last_discharge_ma = 100u;
    policy.capacity_remainder_ma_ms = 3599000u;
    assert(discharge_control_policy_step(&policy, &feedback, 10u,
              &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_CAPACITY && policy.moved_mah == 100u);

    discharge_control_policy_start(&policy, 0u, 1000u, 3200u);
    policy.capacity_limit_mah = 1u;
    policy.last_discharge_ma = 100u;
    policy.capacity_remainder_ma_ms = 3598000u;
    feedback.balance_area_ma_ms = 3000u;
    assert(discharge_control_policy_step(&policy, &feedback, 10u,
              &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_CAPACITY && policy.moved_mah == 1u);

    discharge_control_policy_start(&policy, 0u, 200u, 3200u);
    feedback = sample(100u);
    feedback.pack_mv = 3700u;
    feedback.cell_mv = 3700u;
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    feedback.pack_mv = 3190u;
    feedback.cell_mv = 3190u;
    assert(discharge_control_policy_step(&policy, &feedback, 40u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    DischargeControlDecision finish = DISCHARGE_CONTROL_CONTINUE;
    for (uint32_t time = 60u; time < 3000u; time += 20u) {
        finish = discharge_control_policy_step(&policy, &feedback, time,
                                                &control);
        if (finish != DISCHARGE_CONTROL_CONTINUE) break;
    }
    assert(finish == DISCHARGE_CONTROL_DONE && policy.finishing &&
           policy.finish_checks > 100u);
    discharge_control_policy_start(&policy, 0u, 200u, 3200u);
    feedback = sample(100u);
    feedback.pack_mv = 3190u;
    feedback.cell_mv = 3190u;
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    feedback.current_ma = 200u;
    for (uint32_t time = 40u; time <= 2400u; time += 20u)
        assert(discharge_control_policy_step(&policy, &feedback, time,
                   &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(policy.finishing && policy.finish_checks == 0u);
    feedback.current_ma = 100u;
    finish = DISCHARGE_CONTROL_CONTINUE;
    for (uint32_t time = 2420u; time < 5500u; time += 20u) {
        finish = discharge_control_policy_step(&policy, &feedback, time,
                                                &control);
        if (finish != DISCHARGE_CONTROL_CONTINUE) break;
    }
    assert(finish == DISCHARGE_CONTROL_DONE);
    discharge_control_policy_start(&policy, 0u, 200u, 3200u);
    feedback.pack_mv = 2399u;
    feedback.cell_mv = 2399u;
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_PACK);
    assert(!discharge_control_target_valid(0u));
    assert(!discharge_control_target_valid(150u));
    assert(!discharge_control_target_valid(2100u));
    assert(discharge_control_target_valid(100u));
    assert(discharge_control_target_valid(200u));
    assert(discharge_control_target_valid(1000u));
    assert(discharge_control_target_valid(2000u));
    assert(discharge_control_control_limit(100u) == 130u);
    assert(discharge_control_control_limit(1000u) == 1030u);
    assert(discharge_control_control_limit(2000u) == 2030u);
    discharge_control_policy_start(&policy, 0u, 2000u, 3200u);
    feedback = sample(100u);
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(policy.requested_ma == 2000u && control == 50u);
    feedback = sample(2000u);
    assert(discharge_control_policy_step(&policy, &feedback, 40u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 50u);
    feedback = sample(2051u);
    assert(discharge_control_policy_step(&policy, &feedback, 60u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_OVERCURRENT);
    discharge_control_policy_start(&policy, 0u, 200u, 3200u);
    assert(policy.requested_ma == 100u &&
           policy.startup_request_pending);
    feedback = sample(100u);
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 50u && policy.requested_ma == 200u &&
           !policy.startup_request_pending);
    assert(discharge_control_policy_step(&policy, &feedback, 40u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 51u);
    feedback = sample(251u);
    assert(discharge_control_policy_step(&policy, &feedback, 60u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_OVERCURRENT);
    discharge_control_policy_start(&policy, 0u, 200u, 3200u);
    feedback = sample(100u);
    for (uint32_t time = 20u; time <= 3620u; time += 20u)
        assert(discharge_control_policy_step(&policy, &feedback, time,
                   &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == discharge_control_control_limit(200u));
    assert(discharge_control_policy_step(&policy, &feedback, 3640u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_SATURATED);
    discharge_control_policy_start(&policy, 0u, 1000u, 3200u);
    feedback = sample(100u);
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 50u && policy.requested_ma == 1000u);
    feedback = sample(1000u);
    assert(discharge_control_policy_step(&policy, &feedback, 40u,
               &control) == DISCHARGE_CONTROL_CONTINUE);
    assert(control == 50u);
    feedback = sample(1051u);
    assert(discharge_control_policy_step(&policy, &feedback, 60u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_OVERCURRENT);
    discharge_control_policy_start(&policy, 0u, 1000u, 3200u);
    feedback = sample(151u);
    assert(discharge_control_policy_step(&policy, &feedback, 20u,
               &control) == DISCHARGE_CONTROL_FAULT);
    assert(policy.fault == DISCHARGE_CONTROL_FAULT_OVERCURRENT);
    for (uint8_t cells = 2u; cells <= 6u; ++cells) {
        feedback = sample(0u);
        feedback.cells = cells;
        feedback.pack_mv = (uint16_t)(3800u * cells);
        feedback.cell_sum_mv = feedback.pack_mv;
        feedback.cell_mv = 3780u;
        feedback.other_cell_mv = 3820u;
        assert(discharge_control_rest_reason(&feedback, DISCHARGE_CONTROL_LIION)
               == DISCHARGE_PREFLIGHT_OK);
        feedback.current_ma = 100u;
        discharge_control_policy_start(&policy, 0u, 2000u, 3200u);
        assert(discharge_control_policy_step(&policy, &feedback, 20u, &control)
               == DISCHARGE_CONTROL_CONTINUE);
        unsigned power_limit = 10000000u / feedback.pack_mv;
        assert(policy.requested_ma == (power_limit < 2000u ? power_limit : 2000u));
        feedback.cell_mv = 3190u;
        for (uint32_t t = 40u; t <= 160u; t += 20u)
            assert(discharge_control_policy_step(&policy, &feedback, t, &control)
                   == DISCHARGE_CONTROL_CONTINUE);
        assert(policy.finishing && policy.finish_checks == 0u);
        assert(policy.requested_ma < power_limit);
        feedback.cell_valid = false;
        assert(discharge_control_policy_step(&policy, &feedback, 180u, &control)
               == DISCHARGE_CONTROL_FAULT);
        assert(policy.fault == DISCHARGE_CONTROL_FAULT_CELL);
    }
    puts("emulator manual-stop discharge policy passed");
    return 0;
}
