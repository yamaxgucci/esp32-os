/*
 * ArgonOS - host test runner.
 *
 * Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "test.h"

int ag_test_failures = 0;
int ag_test_checks = 0;

void run_rdcodec_tests(void);
void run_path_tests(void);
void run_cfg_tests(void);
void run_appcfg_tests(void);
void run_edgepull_tests(void);
void run_screen_tests(void);
void run_vtout_tests(void);
void run_vtin_tests(void);
void run_cmdline_tests(void);
void run_lineedit_tests(void);
void run_shell_path_tests(void);
void run_vfs_tests(void);
void run_device_tests(void);
void run_ioclaim_tests(void);
void run_power_tests(void);
void run_journal_tests(void);
void run_axeload_tests(void);
void run_axesig_tests(void);
void run_licence_tests(void);
void run_codepage_tests(void);
void run_hidrep_tests(void);
void run_uac_tests(void);
void run_midi_tests(void);
void run_segapad_tests(void);
void run_cardkb_tests(void);
void run_euicc_tests(void);
void run_mdpad_tests(void);
void run_reslist_tests(void);
void run_arena_tests(void);
void run_twoend_tests(void);
void run_probe_tests(void);
void run_cc_tests(void);
void run_rv32_tests(void);
void run_draw_tests(void);
void run_dsp_tests(void);
void run_wt_tests(void);
void run_ckt_tests(void);
void run_tube_tests(void);
void run_nam_tests(void);
void run_netmsg_tests(void);
void run_rempix_tests(void);
void run_kvm_tests(void);
void run_ws_tests(void);
void run_vid_tests(void);
void run_desktop_tests(void);
void run_fsops_tests(void);
void run_rlink_tests(void);
void run_atproto_tests(void);
void run_cluframe_tests(void);
void run_phonelink_tests(void);
void run_espldr_tests(void);
void run_stm32ldr_tests(void);
void run_place_tests(void);

int main(void)
{
    run_rdcodec_tests();
    run_path_tests();
    run_cfg_tests();
    run_appcfg_tests();
    run_edgepull_tests();
    run_place_tests();
    run_screen_tests();
    run_vtout_tests();
    run_vtin_tests();
    run_cmdline_tests();
    run_lineedit_tests();
    run_shell_path_tests();
    run_vfs_tests();
    run_device_tests();
    run_ioclaim_tests();
    run_power_tests();
    run_journal_tests();
    run_axeload_tests();
    run_axesig_tests();
    run_licence_tests();
    run_codepage_tests();
    run_hidrep_tests();
    run_uac_tests();
    run_midi_tests();
    run_reslist_tests();
    run_arena_tests();
    run_twoend_tests();
    run_probe_tests();
    run_cc_tests();
    run_rv32_tests();
    run_draw_tests();
    run_dsp_tests();
    run_wt_tests();
    run_ckt_tests();
    run_tube_tests();
    run_nam_tests();
    run_netmsg_tests();
    run_rempix_tests();
    run_kvm_tests();
    run_ws_tests();
    run_vid_tests();
    run_desktop_tests();
    run_fsops_tests();
    run_rlink_tests();
    run_atproto_tests();
    run_cluframe_tests();
    run_phonelink_tests();
    run_espldr_tests();
    run_stm32ldr_tests();
    run_segapad_tests();
    run_cardkb_tests();
    run_euicc_tests();
    run_mdpad_tests();

    printf("%d checks, %d failures\n", ag_test_checks, ag_test_failures);
    return ag_test_failures == 0 ? 0 : 1;
}
