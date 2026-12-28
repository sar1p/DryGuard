/**
 * @file model_edge_ai.h
 * @brief Dual-Tree Edge AI Model for ESP32 Proactive Smart Clothesline (DHT11 + 3-API Consensus)
 * Generated: 2026-12-24 15:34 UTC
 * Location: Dayeuhkolot / Telkom University (-6.9733, 107.6303, ADM4 32.04.12.2002)
 * Local-Only Fallback (8-feat): nodes=11, depth=5, F1=0.8034, C1_Rec=0.3525, C1_Prec=0.2792, ~0.67 KB
 *   Active (6/8): rh_pct, dew_point_spread, ldr_norm, rain_norm, delta_temp_10m, delta_ldr_10m
 * Hybrid 3-API Online (10-feat): nodes=13, depth=5, F1=0.8768, C1_Rec=0.8033, C1_Prec=0.4601, ~0.70 KB
 *   Active (4/10): dew_point_spread, ldr_norm, rain_norm, api_rain_risk
 * Combined Dual-Tree Estimated Footprint: ~1.37 KB
 *
 * Contract features[10]:
 *   [0] temp_c
 *   [1] rh_pct
 *   [2] dew_point_spread
 *   [3] ldr_norm
 *   [4] rain_norm
 *   [5] delta_temp_10m
 *   [6] delta_rh_10m
 *   [7] delta_ldr_10m
 *   [8] api_rain_risk
 *   [9] api_cloud_cover
 * Output classes: 0=JEMUR_OPTIMAL, 1=WASPADA_TARIK_PROAKTIF, 2=HUJAN_DARURAT, 3=MALAM_ATAU_LEMBAB
 */

#ifndef MODEL_EDGE_AI_H
#define MODEL_EDGE_AI_H

#include <math.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline float compute_dew_point_spread(float temp_c, float rh_pct) {
    const float a = 17.625f;
    const float b = 243.04f;
    float rh = rh_pct;
    if (rh < 1.0f) rh = 1.0f;
    if (rh > 100.0f) rh = 100.0f;
    float gamma = logf(rh / 100.0f) + (a * temp_c) / (b + temp_c);
    float td = (b * gamma) / (a - gamma);
    return temp_c - td;
}

static inline float compute_drying_index(float temp_c, float rh_pct, float ldr_norm) {
    float t_score = (temp_c - 15.0f) / 20.0f;
    if (t_score < 0.0f) t_score = 0.0f;
    if (t_score > 1.0f) t_score = 1.0f;
    float dry_air = (100.0f - rh_pct) / 70.0f;
    if (dry_air < 0.0f) dry_air = 0.0f;
    if (dry_air > 1.0f) dry_air = 1.0f;
    float sun = ldr_norm;
    if (sun < 0.0f) sun = 0.0f;
    if (sun > 1.0f) sun = 1.0f;
    return 100.0f * (0.45f * dry_air + 0.35f * sun + 0.20f * t_score);
}

/* Offline fallback: Local-Only 8-feature Decision Tree (Modified) */
static inline int predict_clothesline_with_conf(const float features[8], float *confidence_out) {
    if (features[4] <= 0.0636369735f) { /* rain_norm */
        if (features[3] <= 0.122109249f) { /* ldr_norm */
            if (confidence_out != NULL) { *confidence_out = 0.998164f; }
            return 3; /* MALAM_ATAU_LEMBAB */
        } else {
            if (features[2] <= 2.6773777f) { /* dew_point_spread */
                if (confidence_out != NULL) { *confidence_out = 0.759285f; }
                return 3; /* MALAM_ATAU_LEMBAB */
            } else {
                if (features[5] <= 0.308333397f) { /* delta_temp_10m */
                    if (features[1] <= 45.5f) { /* rh_pct */
                        if (confidence_out != NULL) { *confidence_out = 0.849021f; }
                        return 0; /* JEMUR_OPTIMAL */
                    } else {
                        if (confidence_out != NULL) { *confidence_out = 0.518347f; }
                        return 1; /* WASPADA_TARIK_PROAKTIF */
                    }
                } else {
                    if (confidence_out != NULL) { *confidence_out = 0.872676f; }
                    return 0; /* JEMUR_OPTIMAL */
                }
            }
        }
    } else {
        if (confidence_out != NULL) { *confidence_out = 1.000000f; }
        return 2; /* HUJAN_DARURAT */
    }
}

static inline int predict_clothesline(const float features[8]) {
    return predict_clothesline_with_conf(features, NULL);
}

/* Online primary: Hybrid 10-feature Decision Tree (Local 8 + 3-API consensus) */
static inline int predict_clothesline_hybrid(const float features[10], float *confidence_out) {
    if (features[4] <= 0.0636369735f) { /* rain_norm */
        if (features[3] <= 0.129884034f) { /* ldr_norm */
            if (confidence_out != NULL) { *confidence_out = 0.996213f; }
            return 3; /* MALAM_ATAU_LEMBAB */
        } else {
            if (features[8] <= 0.450675189f) { /* api_rain_risk */
                if (features[2] <= 2.68937111f) { /* dew_point_spread */
                    if (confidence_out != NULL) { *confidence_out = 0.799314f; }
                    return 3; /* MALAM_ATAU_LEMBAB */
                } else {
                    if (confidence_out != NULL) { *confidence_out = 0.865953f; }
                    return 0; /* JEMUR_OPTIMAL */
                }
            } else {
                if (features[8] <= 0.726240277f) { /* api_rain_risk */
                    if (features[3] <= 0.584061861f) { /* ldr_norm */
                        if (confidence_out != NULL) { *confidence_out = 0.530211f; }
                        return 0; /* JEMUR_OPTIMAL */
                    } else {
                        if (confidence_out != NULL) { *confidence_out = 0.723663f; }
                        return 1; /* WASPADA_TARIK_PROAKTIF */
                    }
                } else {
                    if (confidence_out != NULL) { *confidence_out = 0.884970f; }
                    return 1; /* WASPADA_TARIK_PROAKTIF */
                }
            }
        }
    } else {
        if (confidence_out != NULL) { *confidence_out = 0.999958f; }
        return 2; /* HUJAN_DARURAT */
    }
}

/* Auto-dispatch: uses Hybrid tree when >= 1 weather API is fresh, else Local-Only fallback */
static inline int predict_clothesline_auto(const float features[10], int api_ok_count, float *confidence_out) {
    if (api_ok_count > 0) {
        return predict_clothesline_hybrid(features, confidence_out);
    }
    return predict_clothesline_with_conf(features, confidence_out);
}

#ifdef __cplusplus
}
#endif

#endif /* MODEL_EDGE_AI_H */
