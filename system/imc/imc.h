// SPDX-License-Identifier: GPL-2.0
// Copyright (C) 2004-2024 Sam Demeulemeester
#ifndef _IMC_H_
#define _IMC_H_

/**
 * DIMM decoder view of the memory controller: per (MC, channel, DIMM)
 * geometry, filled by the family decoder at init (values only).
 */

#define IMC_VIEW_MAX_MC     2
#define IMC_VIEW_MAX_CH     2
#define IMC_VIEW_MAX_DIMM   2

typedef struct {
    uint32_t    size_mb;    // 0 = not populated
    uint8_t     ranks;      // 0 = unknown
    uint8_t     dev_width;  // 0 = unknown
} imc_dimm_view_t;

typedef struct {
    uint8_t         n_mc;       // 0 = no decoder for this family
    uint8_t         n_ch;
    uint64_t        total_mb;   // memory behind the decoder (TOM), 0 = unknown
    imc_dimm_view_t dimm[IMC_VIEW_MAX_MC][IMC_VIEW_MAX_CH][IMC_VIEW_MAX_DIMM];
} imc_view_t;

extern imc_view_t imc_view;

/**
 * Intel MAD address decoder for the client families (SKL to NVL): register
 * snapshot taken at init, decoded by pure integer math.
 */

typedef enum {
    INTEL_MAD_SKL,          // SKL / KBL / CFL / CML: sizes x 1 GB
    INTEL_MAD_ICL,          // RKL: sizes x 512 MB (datasheet vol. 2 636761)
    INTEL_MAD_ADL,          // ADL / RPL: two MCs with the RKL fields
    INTEL_MAD_ARL,          // ARL-S: as ADL, 1-bit fields, no MEMORY_SLICE_HASH
    INTEL_MAD_NVL           // NVL-S: twin MCs as ARL, DIMM geometry in MAD_INTRA
} intel_mad_layout_t;

typedef struct {
    uint32_t    mad_inter;
    uint32_t    mad_intra[2];
    uint32_t    mad_dimm[2];    // not on NVL
    uint32_t    ch_hash;
    uint32_t    ch_ehash;
    uint32_t    mc_hash;        // two-MC layouts only
} intel_mc_snap_t;

typedef struct {
    bool            valid;
    uint8_t         layout;
    intel_mc_snap_t mc[2];      // SKL and ICL layouts: mc[0] only
    uint32_t        tolud;
    uint64_t        tom;
    uint64_t        touud;
    uint64_t        remap_base;     // SKL and ICL layouts only
    uint64_t        remap_limit;
    uint32_t        ms_hash;        // ADL only: MEMORY_SLICE_HASH (MC select)
} intel_mad_snap_t;

extern intel_mad_snap_t intel_mad;

/* Takes the register snapshot and fills imc_view (intel_skl.c, also RKL). */
void get_mad_intel(uintptr_t mchbar_addr, intel_mad_layout_t layout);

/* Same for the two MCs of ADL and ARL (intel_adl.c). */
void get_mad_intel_adl(uintptr_t mchbar_addr, intel_mad_layout_t layout);

/* Fills view from the snapshot. False if unsupported (view untouched). */
bool intel_mad_view(const intel_mad_snap_t *snap, imc_view_t *view);

/* Decodes pa to MC, channel and DIMM. False if pa is not in DRAM. */
bool intel_mad_decode(const intel_mad_snap_t *snap, uint64_t pa, dram_loc_t *loc);

/**
 * AMD Zen address decoder for the client platforms (AM4 / AM5): data fabric
 * DRAM maps of each channel and UMC chip selects, register snapshot taken at
 * init, decoded by pure integer math.
 */

#define AMD_DF_MAX_CH       4       // fabric memory channels (one per UMC)
#define AMD_DF_MAX_MAP      4
#define AMD_UMC_MAX_CS      4

typedef enum {
    AMD_DF_NO_SNAPSHOT,
    AMD_DF_BAD_REVISION,    // no decoder for this DF revision (DF4.5+)
    AMD_DF_BAD_TOPOLOGY,    // several fabric nodes, or not a client part
    AMD_DF_OK
} amd_df_status_t;

typedef enum {
    AMD_DF2,                // Zen, Zen+
    AMD_DF3,                // Zen 2, Zen 3
    AMD_DF3P5,              // some Zen 2 / Zen 3 APUs
    AMD_DF4,                // Zen 4, Zen 5 (AM5)
    AMD_DF4P2               // DF 4.2, Zen 4 APUs (Phoenix): maps moved
} amd_df_rev_t;

typedef struct {
    uint32_t    base;
    uint32_t    limit;
    uint32_t    ctl;        // DF2 / DF3: global hash control, DF4: map control
    uint32_t    intlv;      // DF4 only
    uint32_t    offset;     // normalized address offset, maps 1 and up
} amd_df_map_t;

typedef struct {
    uint32_t    base[AMD_UMC_MAX_CS];
    uint32_t    base_sec[AMD_UMC_MAX_CS];
    uint32_t    mask[AMD_UMC_MAX_CS];       // DDR4: one per CS pair, copied
    uint32_t    mask_sec[AMD_UMC_MAX_CS];
    uint32_t    addr_cfg[AMD_UMC_MAX_CS];   // DDR5 only
    uint32_t    hash_cs[2];
} amd_umc_snap_t;

typedef struct {
    uint32_t        rev_reg;                // D18F0x40 as read
    uint8_t         status;                 // amd_df_status_t
    uint8_t         rev;                    // amd_df_rev_t
    bool            client;                 // AM4 / AM5: one node, known SPD layout
    bool            ddr5;                   // DDR5 platform (AM5)
    bool            umc0_b;                 // UMC0 is board channel B
    bool            split_ch;               // one UMC per board channel half
    uint8_t         n_ch;                   // fabric channels: 2, or 4 if split
    uint32_t        hole_base;
    uint16_t        fabric_id[AMD_DF_MAX_CH];
    amd_df_map_t    map[AMD_DF_MAX_CH][AMD_DF_MAX_MAP];
    amd_umc_snap_t  umc[AMD_DF_MAX_CH];
} amd_df_snap_t;

extern amd_df_snap_t amd_df;

/* Fills view from the snapshot. False if unsupported (view untouched). */
bool amd_df_view(const amd_df_snap_t *snap, imc_view_t *view);

/* Decodes pa to channel and DIMM (or DRAM_DIMM_ANY). False if not in DRAM. */
bool amd_df_decode(const amd_df_snap_t *snap, uint64_t pa, dram_loc_t *loc);

/**
 * Integrated Memory Controler (IMC) Settings Detection Code
 */

/* Memory configuration Detection for 64-bit, pre-Zen AMD Family 0Fh to 16h models */
void get_imc_config_amd_prezen(void);

/* Memory configuration Detection for AMD Zen CPUs */
void get_imc_config_amd_zen(void);

/* Memory configuration Detection for Intel Nehalem / Westmere-EP */
void get_imc_config_intel_nhm(void);

/* Memory configuration Detection for Intel Westmere with graphics (Clarkdale / Arrandale / Havendale) */
void get_imc_config_intel_wmr(void);

/* Memory configuration Detection for Intel Sandy Bridge */
void get_imc_config_intel_snb(void);

/* Memory configuration Detection for Intel Haswell */
void get_imc_config_intel_hsw(void);

/* Memory configuration Detection for Intel Skylake */
void get_imc_config_intel_skl(void);

/* Memory configuration Detection for Intel Xeon Sandy Bridge-EP to Skylake-SP / Cooper Lake */
void get_imc_config_intel_ep(void);

/* Memory configuration Detection for Intel Ice Lake */
void get_imc_config_intel_icl(void);

/* Memory configuration Detection for Intel Alder Lake */
void get_imc_config_intel_adl(void);

/* Memory configuration Detection for Intel Metor Lake */
void get_imc_config_intel_mtl(void);

/* Memory configuration Detection for Intel Nova Lake */
void get_imc_config_intel_nvl(void);

/* Memory configuration Detection for Loongson LoongArch DDR4 CPU family */
void get_imc_config_loongson_ddr4(void);

/**
 * ECC Polling Code for various IMCs
 */

/* ECC Polling Code for AMD Zen CPUs */
void poll_ecc_amd_zen(bool report);

#endif /* _IMC_H_ */
