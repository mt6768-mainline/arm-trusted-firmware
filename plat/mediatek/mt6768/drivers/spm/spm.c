/*
 * Copyright (c) 2019-2026, ARM Limited and Contributors. All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdbool.h>
#include <stddef.h>

#include <common/debug.h>
#include <drivers/delay_timer.h>
#include <lib/bakery_lock.h>
#include <lib/mmio.h>
#include <mt_spm_vcorefs.h>
#include <spm.h>
#include <spm_pmic_wrap.h>

DEFINE_BAKERY_LOCK(spm_lock);

#define SPM_IM_FETCH_TIMEOUT_US		5000
#define SPM_CODE_SWAP_TIMEOUT_US	5000

const char *wakeup_src_str[32] = {
	[0] = "R12_PCM_TIMER",
	[1] = "R12_SSPM_WDT_EVENT_B",
	[2] = "R12_KP_IRQ_B",
	[3] = "R12_APWDT_EVENT_B",
	[4] = "R12_APXGPT1_EVENT_B",
	[5] = "R12_CONN2AP_SPM_WAKEUP_B",
	[6] = "R12_EINT_EVENT_B",
	[7] = "R12_CONN_WDT_IRQ_B",
	[8] = "R12_CCIF0_EVENT_B",
	[9] = "R12_LOWBATTERY_IRQ_B",
	[10] = "R12_SSPM_SPM_IRQ_B",
	[11] = "R12_SCP_SPM_IRQ_B",
	[12] = "R12_SCP_WDT_EVENT_B",
	[13] = "R12_PCM_WDT_WAKEUP_B",
	[14] = "R12_USB_CDSC_B",
	[15] = "R12_USB_POWERDWN_B",
	[16] = "R12_SYS_TIMER_EVENT_B",
	[17] = "R12_EINT_EVENT_SECURE_B",
	[18] = "R12_CCIF1_EVENT_B",
	[19] = "R12_UART0_IRQ_B",
	[20] = "R12_AFE_IRQ_MCU_B",
	[21] = "R12_THERM_CTRL_EVENT_B",
	[22] = "R12_SYS_CIRQ_IRQ_B",
	[23] = "R12_MD2AP_PEER_EVENT_B",
	[24] = "R12_CSYSPWREQ_B",
	[25] = "R12_MD1_WDT_B",
	[26] = "R12_CLDMA_EVENT_B",
	[27] = "R12_SEJ_WDT_GPT_B",
	[28] = "R12_ALL_SSPM_WAKEUP_B",
	[29] = "R12_CPU_IRQ_B",
	[30] = "R12_CPU_WFI_AND_B"
};

const char *spm_get_firmware_version(void)
{
	const struct pcm_desc *pcmdesc = spm_get_pcm_desc(SPMFW_LP4X_2CH_3600);

	if (pcmdesc != NULL) {
		return pcmdesc->version;
	}

	return "SPM_FW_NOT_LOADED";
}

void spm_lock_init(void)
{
	bakery_lock_init(&spm_lock);
}

void spm_lock_get(void)
{
	bakery_lock_get(&spm_lock);
}

void spm_lock_release(void)
{
	bakery_lock_release(&spm_lock);
}

void spm_set_bootaddr(unsigned long bootaddr)
{
	/* initialize core4~7 boot entry address */
	mmio_write_32(SW2SPM_MAILBOX_3, bootaddr);
}

void spm_set_cpu_status(int cpu)
{
	if ((cpu >= 0) && (cpu < 8)) {
		mmio_write_32(ROOT_CPUTOP_ADDR, (1U << cpu));
		mmio_write_32(ROOT_CORE_ADDR, MP0_CPU0_PWR_CON + (cpu * 0x4U));
	} else {
		ERROR("%s: error cpu number %d\n", __func__, cpu);
	}
}

static void spm_code_swapping(void)
{
	uint32_t con1;
	int retry = 0;

	con1 = mmio_read_32(SPM_WAKEUP_EVENT_MASK);

	mmio_write_32(SPM_WAKEUP_EVENT_MASK, (con1 & ~(0x1U)));
	mmio_write_32(SPM_CPU_WAKEUP_EVENT, 1);

	while ((mmio_read_32(SPM_IRQ_STA) & PCM_IRQ_ROOT_MASK_LSB) == 0U) {
		if (retry > SPM_CODE_SWAP_TIMEOUT_US) {
			ERROR("[%s] r15: 0x%x, r6: 0x%x, r1: 0x%x, pcmsta: 0x%x, irqsta: 0x%x\n",
			      __func__,
			      mmio_read_32(PCM_REG15_DATA),
			      mmio_read_32(PCM_REG6_DATA),
			      mmio_read_32(PCM_REG1_DATA),
			      mmio_read_32(PCM_FSM_STA),
			      mmio_read_32(SPM_IRQ_STA));
			break;
		}
		udelay(1);
		retry++;
	}

	mmio_write_32(SPM_CPU_WAKEUP_EVENT, 0);
	mmio_write_32(SPM_WAKEUP_EVENT_MASK, con1);
}

void spm_reset_and_init_pcm(const struct pcm_desc *pcmdesc)
{
	uint32_t con1;
	bool first_load_fw = true;

	if ((mmio_read_32(PCM_REG1_DATA) == 0x1U) &&
	    (mmio_read_32(PCM_REG15_DATA) != 0x0U)) {
		first_load_fw = false;
	}

	if (!first_load_fw) {
		/* SPM code swapping */
		spm_code_swapping();

		/* Backup PCM r0 -> SPM_POWER_ON_VAL0 before reset PCM */
		mmio_write_32(SPM_POWER_ON_VAL0, mmio_read_32(PCM_REG0_DATA));
	}

	/* disable r0 and r7 to control power */
	mmio_write_32(PCM_PWR_IO_EN, 0);

	/* disable pcm timer after leaving FW */
	mmio_write_32(PCM_CON1, SPM_REGWR_CFG_KEY |
		      (mmio_read_32(PCM_CON1) & ~PCM_TIMER_EN_LSB));

	/* reset PCM */
	mmio_write_32(PCM_CON0, SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB | PCM_SW_RESET_LSB);
	mmio_write_32(PCM_CON0, SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB);
	if ((mmio_read_32(PCM_FSM_STA) & 0x7fffffU) != PCM_FSM_STA_DEF) {
		ERROR("reset pcm(PCM_FSM_STA=0x%x)\n", mmio_read_32(PCM_FSM_STA));
	}

	/* init PCM_CON0 (disable event vector) */
	mmio_write_32(PCM_CON0, SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB | EN_IM_SLEEP_DVS_LSB);

	/* init PCM_CON1 (disable PCM timer but keep PCM WDT setting) */
	con1 = mmio_read_32(PCM_CON1) & PCM_WDT_WAKE_MODE_LSB;
	mmio_write_32(PCM_CON1, con1 | SPM_REGWR_CFG_KEY | EVENT_LOCK_EN_LSB |
		      SPM_SRAM_ISOINT_B_LSB |
		      (pcmdesc->replace ? 0U : IM_NONRP_EN_LSB) |
		      MIF_APBEN_LSB | SCP_APB_INTERNAL_EN_LSB);
}

void spm_kick_im_to_fetch(const struct pcm_desc *pcmdesc)
{
	uint32_t ptr, len, con0;

	/* tell IM where PCM code is (use slave mode if code already loaded) */
	ptr = (uint32_t)(uintptr_t)pcmdesc->base;
	len = (uint32_t)pcmdesc->size - 1U;
	if ((mmio_read_32(PCM_IM_PTR) != ptr) ||
	    (mmio_read_32(PCM_IM_LEN) != len) ||
	    (pcmdesc->sess > 2U)) {
		mmio_write_32(PCM_IM_PTR, ptr);
		mmio_write_32(PCM_IM_LEN, len);
	} else {
		mmio_write_32(PCM_CON1, mmio_read_32(PCM_CON1) |
			      SPM_REGWR_CFG_KEY | IM_SLAVE_LSB);
	}

	/* kick IM to fetch (only toggle IM_KICK) */
	con0 = mmio_read_32(PCM_CON0) & ~(IM_KICK_L_LSB | PCM_KICK_L_LSB);
	mmio_write_32(PCM_CON0, con0 | SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB | IM_KICK_L_LSB);
	mmio_write_32(PCM_CON0, con0 | SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB);
}

void spm_init_pcm_register(void)
{
	/* init r0 with POWER_ON_VAL0 */
	mmio_write_32(PCM_REG_DATA_INI, mmio_read_32(SPM_POWER_ON_VAL0));
	mmio_write_32(PCM_PWR_IO_EN, PCM_RF_SYNC_R0);
	mmio_write_32(PCM_PWR_IO_EN, 0);

	/* init r7 with POWER_ON_VAL1 */
	mmio_write_32(PCM_REG_DATA_INI, mmio_read_32(SPM_POWER_ON_VAL1));
	mmio_write_32(PCM_PWR_IO_EN, PCM_RF_SYNC_R7);
	mmio_write_32(PCM_PWR_IO_EN, 0);
}

void spm_init_event_vector(const struct pcm_desc *pcmdesc)
{
	mmio_write_32(PCM_EVENT_VECTOR0, pcmdesc->vec0);
	mmio_write_32(PCM_EVENT_VECTOR1, pcmdesc->vec1);
	mmio_write_32(PCM_EVENT_VECTOR2, pcmdesc->vec2);
	mmio_write_32(PCM_EVENT_VECTOR3, pcmdesc->vec3);
	mmio_write_32(PCM_EVENT_VECTOR4, pcmdesc->vec4);
	mmio_write_32(PCM_EVENT_VECTOR5, pcmdesc->vec5);
	mmio_write_32(PCM_EVENT_VECTOR6, pcmdesc->vec6);
	mmio_write_32(PCM_EVENT_VECTOR7, pcmdesc->vec7);
	mmio_write_32(PCM_EVENT_VECTOR8, pcmdesc->vec8);
	mmio_write_32(PCM_EVENT_VECTOR9, pcmdesc->vec9);
	mmio_write_32(PCM_EVENT_VECTOR10, pcmdesc->vec10);
	mmio_write_32(PCM_EVENT_VECTOR11, pcmdesc->vec11);
	mmio_write_32(PCM_EVENT_VECTOR12, pcmdesc->vec12);
	mmio_write_32(PCM_EVENT_VECTOR13, pcmdesc->vec13);
	mmio_write_32(PCM_EVENT_VECTOR14, pcmdesc->vec14);
	mmio_write_32(PCM_EVENT_VECTOR15, pcmdesc->vec15);
}

void spm_set_power_control(const struct pwr_ctrl *pwrctrl)
{
	mmio_write_32(SPM_AP_STANDBY_CON,
		      ((pwrctrl->wfi_op & 0x1U) << 0) |
		      ((pwrctrl->wfi_type & 0x1U) << 1) |
		      ((pwrctrl->mp0_cputop_idle_mask & 0x1U) << 2) |
		      ((pwrctrl->mp1_cputop_idle_mask & 0x1U) << 3) |
		      ((pwrctrl->mcusys_idle_mask & 0x1U) << 4) |
		      ((pwrctrl->mm_mask_b & 0x3U) << 16) |
		      ((pwrctrl->md_ddr_en_0_dbc_en & 0x1U) << 18) |
		      ((pwrctrl->md_ddr_en_1_dbc_en & 0x1U) << 19) |
		      ((pwrctrl->md_mask_b & 0x3U) << 20) |
		      ((pwrctrl->sspm_mask_b & 0x1U) << 22) |
		      ((pwrctrl->scp_mask_b & 0x1U) << 23) |
		      ((pwrctrl->srcclkeni_mask_b & 0x1U) << 24) |
		      ((pwrctrl->md_apsrc_1_sel & 0x1U) << 25) |
		      ((pwrctrl->md_apsrc_0_sel & 0x1U) << 26) |
		      ((pwrctrl->conn_ddr_en_dbc_en & 0x1U) << 27) |
		      ((pwrctrl->conn_mask_b & 0x1U) << 28) |
		      ((pwrctrl->conn_apsrc_sel & 0x1U) << 29) |
		      ((pwrctrl->conn_srcclkena_sel_mask & 0x3U) << 30));

	/* Set spm to connsys ack wait value and set hw unmask */
	if ((pwrctrl->conn_mask_b & 0x1U) || (pwrctrl->md_mask_b & 0x1U)) {
		mmio_write_32(SPM2CONN_ACK_WAIT_CYCLE,
			      SPM2CONN_ACK_WAIT_CYCLE_VALUE);
	}

	mmio_write_32(SPM_SRC_REQ,
		      ((pwrctrl->spm_apsrc_req & 0x1U) << 0) |
		      ((pwrctrl->spm_f26m_req & 0x1U) << 1) |
		      ((pwrctrl->spm_infra_req & 0x1U) << 3) |
		      ((pwrctrl->spm_vrf18_req & 0x1U) << 4) |
		      ((pwrctrl->spm_ddren_req & 0x1U) << 7) |
		      ((pwrctrl->spm_rsv_src_req & 0x7U) << 8) |
		      ((pwrctrl->spm_ddren_2_req & 0x1U) << 11) |
		      ((pwrctrl->cpu_md_dvfs_sop_force_on & 0x1U) << 16));

	mmio_write_32(SPM_SRC_MASK,
		      ((pwrctrl->csyspwreq_mask & 0x1U) << 0) |
		      ((pwrctrl->ccif0_md_event_mask_b & 0x1U) << 1) |
		      ((pwrctrl->ccif0_ap_event_mask_b & 0x1U) << 2) |
		      ((pwrctrl->ccif1_md_event_mask_b & 0x1U) << 3) |
		      ((pwrctrl->ccif1_ap_event_mask_b & 0x1U) << 4) |
		      ((pwrctrl->ccif2_md_event_mask_b & 0x1U) << 5) |
		      ((pwrctrl->ccif2_ap_event_mask_b & 0x1U) << 6) |
		      ((pwrctrl->ccif3_md_event_mask_b & 0x1U) << 7) |
		      ((pwrctrl->ccif3_ap_event_mask_b & 0x1U) << 8) |
		      ((pwrctrl->md_srcclkena_0_infra_mask_b & 0x1U) << 9) |
		      ((pwrctrl->md_srcclkena_1_infra_mask_b & 0x1U) << 10) |
		      ((pwrctrl->conn_srcclkena_infra_mask_b & 0x1U) << 11) |
		      ((pwrctrl->ufs_infra_req_mask_b & 0x1U) << 12) |
		      ((pwrctrl->srcclkeni_infra_mask_b & 0x1U) << 13) |
		      ((pwrctrl->md_apsrc_req_0_infra_mask_b & 0x1U) << 14) |
		      ((pwrctrl->md_apsrc_req_1_infra_mask_b & 0x1U) << 15) |
		      ((pwrctrl->conn_apsrcreq_infra_mask_b & 0x1U) << 16) |
		      ((pwrctrl->ufs_srcclkena_mask_b & 0x1U) << 17) |
		      ((pwrctrl->md_vrf18_req_0_mask_b & 0x1U) << 18) |
		      ((pwrctrl->md_vrf18_req_1_mask_b & 0x1U) << 19) |
		      ((pwrctrl->ufs_vrf18_req_mask_b & 0x1U) << 20) |
		      ((pwrctrl->gce_vrf18_req_mask_b & 0x1U) << 21) |
		      ((pwrctrl->conn_infra_req_mask_b & 0x1U) << 22) |
		      ((pwrctrl->gce_apsrc_req_mask_b & 0x1U) << 23) |
		      ((pwrctrl->disp0_apsrc_req_mask_b & 0x1U) << 24) |
		      ((pwrctrl->disp1_apsrc_req_mask_b & 0x1U) << 25) |
		      ((pwrctrl->mfg_req_mask_b & 0x1U) << 26) |
		      ((pwrctrl->vdec_req_mask_b & 0x1U) << 27) |
		      ((pwrctrl->mcu_apsrcreq_infra_mask_b & 0x1U) << 28));

	mmio_write_32(SPM_SRC2_MASK,
		      ((pwrctrl->md_ddr_en_0_mask_b & 0x1U) << 0) |
		      ((pwrctrl->md_ddr_en_1_mask_b & 0x1U) << 1) |
		      ((pwrctrl->conn_ddr_en_mask_b & 0x1U) << 2) |
		      ((pwrctrl->ddren_sspm_apsrc_req_mask_b & 0x1U) << 3) |
		      ((pwrctrl->ddren_scp_apsrc_req_mask_b & 0x1U) << 4) |
		      ((pwrctrl->disp0_ddren_mask_b & 0x1U) << 5) |
		      ((pwrctrl->disp1_ddren_mask_b & 0x1U) << 6) |
		      ((pwrctrl->gce_ddren_mask_b & 0x1U) << 7) |
		      ((pwrctrl->ddren_emi_self_refresh_ch0_mask_b & 0x1U) << 8) |
		      ((pwrctrl->ddren_emi_self_refresh_ch1_mask_b & 0x1U) << 9) |
		      ((pwrctrl->mcu_apsrc_req_mask_b & 0x1U) << 10) |
		      ((pwrctrl->mcu_ddren_mask_b & 0x1U) << 11));

	mmio_write_32(SPM_WAKEUP_EVENT_MASK,
		      ((pwrctrl->spm_wakeup_event_mask & 0xffffffffU) << 0));

	mmio_write_32(SPM_WAKEUP_EVENT_EXT_MASK,
		      ((pwrctrl->spm_wakeup_event_ext_mask & 0xffffffffU) << 0));

	mmio_write_32(SPM_SRC3_MASK,
		      ((pwrctrl->md_ddr_en_2_0_mask_b & 0x1U) << 0) |
		      ((pwrctrl->md_ddr_en_2_1_mask_b & 0x1U) << 1) |
		      ((pwrctrl->conn_ddr_en_2_mask_b & 0x1U) << 2) |
		      ((pwrctrl->ddren2_sspm_apsrc_req_mask_b & 0x1U) << 3) |
		      ((pwrctrl->ddren2_scp_apsrc_req_mask_b & 0x1U) << 4) |
		      ((pwrctrl->disp0_ddren2_mask_b & 0x1U) << 5) |
		      ((pwrctrl->disp1_ddren2_mask_b & 0x1U) << 6) |
		      ((pwrctrl->gce_ddren2_mask_b & 0x1U) << 7) |
		      ((pwrctrl->ddren2_emi_self_refresh_ch0_mask_b & 0x1U) << 8) |
		      ((pwrctrl->ddren2_emi_self_refresh_ch1_mask_b & 0x1U) << 9) |
		      ((pwrctrl->mcu_ddren_2_mask_b & 0x1U) << 10));

	mmio_write_32(MP0_CPU0_WFI_EN, (pwrctrl->mp0_cpu0_wfi_en & 0x1U));
	mmio_write_32(MP0_CPU1_WFI_EN, (pwrctrl->mp0_cpu1_wfi_en & 0x1U));
	mmio_write_32(MP0_CPU2_WFI_EN, (pwrctrl->mp0_cpu2_wfi_en & 0x1U));
	mmio_write_32(MP0_CPU3_WFI_EN, (pwrctrl->mp0_cpu3_wfi_en & 0x1U));
	mmio_write_32(MP0_CPU4_WFI_EN, (pwrctrl->mp0_cpu4_wfi_en & 0x1U));
	mmio_write_32(MP0_CPU5_WFI_EN, (pwrctrl->mp0_cpu5_wfi_en & 0x1U));
	mmio_write_32(MP0_CPU6_WFI_EN, (pwrctrl->mp0_cpu6_wfi_en & 0x1U));
	mmio_write_32(MP0_CPU7_WFI_EN, (pwrctrl->mp0_cpu7_wfi_en & 0x1U));
}

void spm_disable_pcm_timer(void)
{
	mmio_clrsetbits_32(PCM_CON1, PCM_TIMER_EN_LSB, SPM_REGWR_CFG_KEY);
}

void spm_set_wakeup_event(const struct pwr_ctrl *pwrctrl)
{
	uint32_t val, mask, isr;

	val = pwrctrl->timer_val ? pwrctrl->timer_val : PCM_TIMER_MAX;
	mmio_write_32(PCM_TIMER_VAL, val);
	mmio_setbits_32(PCM_CON1, SPM_REGWR_CFG_KEY | PCM_TIMER_EN_LSB);

	mask = pwrctrl->wake_src;

	if (pwrctrl->csyspwreq_mask) {
		mask &= ~WAKE_SRC_R12_CSYSPWREQ_B;
	}

	mmio_write_32(SPM_WAKEUP_EVENT_MASK, ~mask);

	isr = mmio_read_32(SPM_IRQ_MASK) & SPM_TWAM_IRQ_MASK_LSB;
	mmio_write_32(SPM_IRQ_MASK, isr | ISRM_RET_IRQ_AUX);
}

void spm_set_pcm_flags(struct pwr_ctrl *pwrctrl)
{
	mmio_write_32(SPM_SW_FLAG, pwrctrl->pcm_flags);
#if !SPM_FW_NO_RESUME
	pwrctrl->pcm_flags1 |= SPM_FLAG1_DISABLE_NO_RESUME;
#endif
	mmio_write_32(SPM_SW_RSV_2, pwrctrl->pcm_flags1);
}

void spm_kick_pcm_to_run(struct pwr_ctrl *pwrctrl)
{
	uint32_t con0;
	int retry = 0;

	/* init register to match PCM expectation */
	mmio_write_32(SPM_MAS_PAUSE_MASK_B, 0xffffffffU);
	mmio_write_32(SPM_MAS_PAUSE2_MASK_B, 0xffffffffU);
	mmio_write_32(PCM_REG_DATA_INI, 0);

	spm_set_pcm_flags(pwrctrl);

	/* enable r0 and r7 to control power */
	mmio_write_32(PCM_PWR_IO_EN, PCM_PWRIO_EN_R0 | PCM_PWRIO_EN_R7);

	/* wait for IM ready */
	while ((mmio_read_32(PCM_FSM_STA) & (0x7U << 7)) != (0x4U << 7)) {
		if (retry > SPM_IM_FETCH_TIMEOUT_US) {
			ERROR("SPM: IM fetch timeout (PCM_FSM_STA=0x%x, IM_PTR=0x%x, IM_LEN=0x%x)\n",
			      mmio_read_32(PCM_FSM_STA),
			      mmio_read_32(PCM_IM_PTR),
			      mmio_read_32(PCM_IM_LEN));
			break;
		}
		udelay(1);
		retry++;
	}

	/* kick PCM to run (only toggle PCM_KICK) */
	con0 = mmio_read_32(PCM_CON0) & ~(IM_KICK_L_LSB | PCM_KICK_L_LSB);
	mmio_write_32(PCM_CON0, con0 | SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB | PCM_KICK_L_LSB);
	mmio_write_32(PCM_CON0, con0 | SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB);
}

void spm_set_pcm_wdt(int en)
{
	if (en) {
		mmio_clrsetbits_32(PCM_CON1, PCM_WDT_WAKE_MODE_LSB,
				   SPM_REGWR_CFG_KEY);

		if (mmio_read_32(PCM_TIMER_VAL) > PCM_TIMER_MAX) {
			mmio_write_32(PCM_TIMER_VAL, PCM_TIMER_MAX);
		}
		mmio_write_32(PCM_WDT_VAL,
			      mmio_read_32(PCM_TIMER_VAL) + PCM_WDT_TIMEOUT);
		mmio_setbits_32(PCM_CON1, SPM_REGWR_CFG_KEY | PCM_WDT_EN_LSB);
	} else {
		mmio_clrsetbits_32(PCM_CON1, PCM_WDT_EN_LSB,
				   SPM_REGWR_CFG_KEY);
	}
}

void spm_send_cpu_wakeup_event(void)
{
	/* clear PCM_REG_DATA_INI which is pcm assert address */
	mmio_write_32(PCM_REG_DATA_INI, 0);

	/* Workaround for spmfw v4.6 or later version */
	mmio_write_32(SW2SPM_MAILBOX_1, 1);

	mmio_write_32(SPM_CPU_WAKEUP_EVENT, 1);
}

void spm_get_wakeup_status(struct wake_status *wakesta)
{
	wakesta->assert_pc = mmio_read_32(PCM_REG_DATA_INI);
	wakesta->r12 = mmio_read_32(SPM_SW_RSV_0);
	wakesta->r12_ext = mmio_read_32(PCM_REG12_EXT_DATA);
	wakesta->raw_sta = mmio_read_32(SPM_WAKEUP_STA);
	wakesta->raw_ext_sta = mmio_read_32(SPM_WAKEUP_EXT_STA);
	wakesta->wake_misc = mmio_read_32(SPM_BSI_D0_SR);
	wakesta->timer_out = mmio_read_32(SPM_BSI_D1_SR);
	wakesta->r13 = mmio_read_32(PCM_REG13_DATA);
	wakesta->idle_sta = mmio_read_32(SUBSYS_IDLE_STA);
	wakesta->req_sta = mmio_read_32(SRC_REQ_STA);
	wakesta->sw_flag = mmio_read_32(SPM_SW_FLAG);
	wakesta->sw_flag1 = mmio_read_32(SPM_SW_RSV_2);
	wakesta->r15 = mmio_read_32(PCM_REG15_DATA);
	wakesta->debug_flag = mmio_read_32(SPM_SW_DEBUG);
	wakesta->debug_flag1 = mmio_read_32(WDT_LATCH_SPARE0_FIX);
	wakesta->event_reg = mmio_read_32(SPM_BSI_D2_SR);
	wakesta->isr = mmio_read_32(SPM_IRQ_STA);
}

void spm_clean_after_wakeup(void)
{
	mmio_write_32(SPM_SW_RSV_0,
		      mmio_read_32(SPM_WAKEUP_STA) |
		      mmio_read_32(SPM_SW_RSV_0));
	mmio_write_32(SPM_CPU_WAKEUP_EVENT, 0);
	mmio_write_32(SPM_WAKEUP_EVENT_MASK, ~0U);
	mmio_setbits_32(SPM_IRQ_MASK, ISRM_ALL_EXC_TWAM);
	mmio_write_32(SPM_IRQ_STA, ISRC_ALL_EXC_TWAM);
	mmio_write_32(SPM_SWINT_CLR, PCM_SW_INT_ALL);
	mmio_write_32(SPM2CONN_ACK_WAIT_CYCLE, SPM2CONN_ACK_WAIT_MASK_VALUE);
}

void spm_ext_int_wakeup_req_clr(void)
{
	mmio_write_32(EXT_INT_WAKEUP_REQ_CLR, mmio_read_32(ROOT_CPUTOP_ADDR));
}

void spm_output_wake_reason(struct wake_status *wakesta, const char *scenario)
{
	uint32_t i;

	if (wakesta->assert_pc != 0U) {
		INFO("%s: PCM ASSERT AT %u, ULPOSC_CON = 0x%x\n",
		     scenario, wakesta->assert_pc, mmio_read_32(ULPOSC_CON));
		goto spm_debug_flags;
	}

	for (i = 0U; i < 31U; i++) {
		if (wakesta->r12 & (1U << i)) {
			INFO("%s: wake up by %s, timer_out = %u\n",
			     scenario, wakeup_src_str[i], wakesta->timer_out);
			break;
		}
	}

spm_debug_flags:
	INFO("r15 = 0x%x, r13 = 0x%x, debug_flag = 0x%x 0x%x\n",
	     wakesta->r15, wakesta->r13, wakesta->debug_flag,
	     wakesta->debug_flag1);
	INFO("sw_flag = 0x%x 0x%x, r12 = 0x%x, r12_ext = 0x%x\n",
	     wakesta->sw_flag, wakesta->sw_flag1, wakesta->r12,
	     wakesta->r12_ext);
	INFO("idle_sta = 0x%x, req_sta =  0x%x, event_reg = 0x%x\n",
	     wakesta->idle_sta, wakesta->req_sta, wakesta->event_reg);
	INFO("isr = 0x%x, raw_sta = 0x%x, raw_ext_sta = 0x%x\n",
	     wakesta->isr, wakesta->raw_sta, wakesta->raw_ext_sta);
	INFO("wake_misc = 0x%x\n", wakesta->wake_misc);
}

static void spm_register_init(void)
{
	/* enable register control */
	mmio_write_32(POWERON_CONFIG_EN,
		      SPM_REGWR_CFG_KEY | BCLK_CG_EN_LSB | MD_BCLK_CG_EN_LSB);

	/* init power control register (SPM_POWER_ON_VAL0 is initialized by dramc) */
	mmio_write_32(SPM_POWER_ON_VAL1, POWER_ON_VAL1_DEF);
	mmio_write_32(PCM_PWR_IO_EN, 0);

	/* reset PCM */
	mmio_write_32(PCM_CON0, SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB | PCM_SW_RESET_LSB);
	mmio_write_32(PCM_CON0, SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB);
	if ((mmio_read_32(PCM_FSM_STA) & 0x7fffffU) != PCM_FSM_STA_DEF) {
		ERROR("SPM: PCM reset failed (PCM_FSM_STA=0x%x)\n",
		      mmio_read_32(PCM_FSM_STA));
	}

	/* init PCM control register */
	mmio_write_32(PCM_CON0, SPM_REGWR_CFG_KEY | PCM_CK_EN_LSB | EN_IM_SLEEP_DVS_LSB);
	mmio_write_32(PCM_CON1, SPM_REGWR_CFG_KEY | EVENT_LOCK_EN_LSB |
		      SPM_SRAM_ISOINT_B_LSB | MIF_APBEN_LSB |
		      SCP_APB_INTERNAL_EN_LSB);
	mmio_write_32(PCM_IM_PTR, 0);
	mmio_write_32(PCM_IM_LEN, 0);

	mmio_write_32(SPM_CLK_CON, mmio_read_32(SPM_CLK_CON) | (0x3U << 2) |
		      SPM_LOCK_INFRA_DCM_LSB | (1U << 6) |
		      CLKSQ1_SEL_CTRL_LSB | SRCLKEN0_EN_LSB |
		      (0x10U << 23));

	/* clean wakeup event raw status */
	mmio_write_32(SPM_WAKEUP_EVENT_MASK, SPM_WAKEUP_EVENT_MASK_DEF);

	/* clean ISR status */
	mmio_write_32(SPM_IRQ_MASK, ISRM_ALL);
	mmio_write_32(SPM_IRQ_STA, ISRC_ALL);
	mmio_write_32(SPM_SWINT_CLR, PCM_SW_INT_ALL);

	/* init r7 with POWER_ON_VAL1 */
	mmio_write_32(PCM_REG_DATA_INI, mmio_read_32(SPM_POWER_ON_VAL1));
	mmio_write_32(PCM_PWR_IO_EN, PCM_RF_SYNC_R7);
	mmio_write_32(PCM_PWR_IO_EN, 0);

	mmio_write_32(DDR_EN_DBC_LEN, 0x154U | (0x154U << 10) | (0x154U << 20));
	mmio_write_32(SPARE_ACK_MASK,
		      (mmio_read_32(SPARE_ACK_MASK) & ~(0x1U << 1)) | 0x1U);
	mmio_write_32(SPM_PC_TRACE_CON, 0x8U | SPM_PC_TRACE_HW_EN_LSB);

	/*
	 * Init armpll gating setting, 0: hw mode, 1: sw mode
	 * HW mode: spm control. SW mode: sspm control
	 * bit[0]: armpll, bit[1]: armbpll, bit[2]: ccipll, bit[3]: armbbpll
	 */
	mmio_write_32(AMRPLL_CLK_SEL,
		      ARMPLL_CLK_SEL_LSB | ARMBPLL_CLK_SEL_LSB |
		      ARMBBPLL_CLK_SEL_LSB);

	/* Change XO settle time from 3ms (default) to 1ms */
	mmio_write_32(SPM_CLK_SETTLE, 0x21U);
}

void spm_boot_init(void)
{
	NOTICE("%s() start\n", __func__);

	spm_lock_init();
	spm_register_init();
	mt_spm_pmic_wrap_set_phase(PMIC_WRAP_PHASE_ALLINONE);
	spm_load_pcm_firmware();
	// spm_vcorefs_init();

	NOTICE("%s() end\n", __func__);
}
