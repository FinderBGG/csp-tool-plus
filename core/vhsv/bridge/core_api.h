#pragma once
#include <stdint.h>
#if defined(_WIN32)
# if defined(CSP_VHSV_BUILD_DLL)
#  define VHSV_API __declspec(dllexport)
# else
#  define VHSV_API __declspec(dllimport)
# endif
#else
# define VHSV_API
#endif
#ifdef __cplusplus
extern "C" {
#endif
// ABI 1. Independent math component, NOT a CSP SDK loader or native UI hook.
// model: 0=V-HSV (Value-weighted HSV), 1=ordinary HSV. Four input/output float32 values.
// Return 1 on success; 0 for invalid pointers/model/non-finite input. On error output is unchanged.
// Caller owns valid buffers. Inputs are copied first, permitting in-place conversion.
VHSV_API uint32_t CSP_VHSV_ABIVersion(void);
VHSV_API int CSP_VHSV_Forward(uint32_t model,const float v_s_h6_a[4],float b_g_r_a[4]);
VHSV_API int CSP_VHSV_Inverse(uint32_t model,const float b_g_r_a[4],float v_s_h6_a[4]);
VHSV_API int CSP_VHSV_FromUI(double hue_degrees,double saturation_percent,double value_percent,double alpha,float v_s_h6_a[4]);
#ifdef __cplusplus
}
#endif
