// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2004-2026 Sam Demeulemeester
//
// ------------------------
//
// Platform-specific code for IMC configuration, ECC support, etc.
//

#include <stdbool.h>

#include "config.h"
#include "cpuinfo.h"

#include "memctrl.h"
#include "imc/imc.h"

#include "display.h"

imc_info_t imc = {"UNDEF", 0, 0, 0, 0, 0, 0, 0, 0};

ecc_info_t ecc_status = {false, ECC_ERR_NONE, 0, 0, 0, 0};

// ---------------------
// -- Public function --
// ---------------------

void memctrl_init(void)
{
    ecc_status.ecc_enabled = false;

    if (!enable_mch_read) {
        return;
    }

    switch(imc.family) {
      case IMC_K8:
      case IMC_K10:
      case IMC_K11:
      case IMC_K12:
      case IMC_K14:
      case IMC_K15:
      case IMC_K16:
        get_imc_config_amd_prezen();
        break;
      case IMC_K17:
      case IMC_K19_VRM:
      case IMC_K19_CZN:
      case IMC_K19_RPL:
      case IMC_K19_RBT:
      case IMC_K19_PHX:
      case IMC_K1A_STP:
      case IMC_K1A_GRG:
      case IMC_K1A_KRN:
      case IMC_K1A_STH:
        get_imc_config_amd_zen();
        break;
      case IMC_NHM:
      case IMC_NHM_E:
      case IMC_WMR_E:
        get_imc_config_intel_nhm();
        break;
      case IMC_WMR:
        get_imc_config_intel_wmr();
        break;
      case IMC_SNB:
      case IMC_IVB:
        get_imc_config_intel_snb();
        break;
      case IMC_HSW:
        get_imc_config_intel_hsw();
        break;
      case IMC_SKL:
      case IMC_KBL:
        get_imc_config_intel_skl();
        break;
      case IMC_SNB_E:
      case IMC_IVB_E:
      case IMC_HSW_E:
      case IMC_BDW_E:
      case IMC_BDW_DE:
        get_imc_config_intel_ep();
        break;
      case IMC_RKL:
        get_imc_config_intel_icl();
        break;
      case IMC_RPL:
      case IMC_ADL:
        get_imc_config_intel_adl();
        break;
      case IMC_ARL:
      case IMC_MTL:
      case IMC_LNL:
      case IMC_PTL:
        get_imc_config_intel_mtl();
        break;
      case IMC_NVL_S:
        get_imc_config_intel_nvl();
        break;
      default:
        break;
    }

    // Consistency check
    if (imc.tCL == 0 || imc.tRCD == 0 || imc.tRP == 0 || imc.tRAS == 0) {
        imc.freq = 0;
    }
}

void memctrl_poll_ecc(void)
{
    if (!ecc_status.ecc_enabled) {
        return;
    }

    switch(imc.family) {
      case IMC_K17:
      case IMC_K19_VRM:
      case IMC_K19_CZN:
      case IMC_K19_RPL:
      case IMC_K19_RBT:
      case IMC_K19_PHX:
      case IMC_K1A_STP:
      case IMC_K1A_GRG:
      case IMC_K1A_KRN:
      case IMC_K1A_STH:
        poll_ecc_amd_zen(true);
        break;
      default:
        break;
    }
}
