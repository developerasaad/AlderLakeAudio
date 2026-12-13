// Derived from TGLDmic: Copyright (c) 2026, Konstantinos (labrouss) and
// TGLDmic contributors. BSD-3-Clause; see TGLDmic/LICENSE.
// Modifications: Copyright (c) 2026 Asaad Khan. All rights reserved.
// See LICENSE and NOTICE at the repository root.
// SOF IPC3 message descriptor and the STREAM_PCM_PARAMS word indices the driver
// patches at run time. The capture message script is in DmicHardwareProfile.hpp.
#pragma once
#include <stdint.h>
struct IpcMsg { uint32_t cmd; uint16_t words; uint16_t patch; const uint32_t *data; const char *name; };
enum : uint16_t { kPatchNone = 0, kPatchPcmParams = 1 };
// STREAM_PCM_PARAMS layout (word index into the full message incl. 8-byte header):
//  [2] comp_id (host PCM6C = 0x32)   [8] buffer.phy_addr (page table, <4 GB)
//  [9] buffer.pages                  [10] buffer.size (ring bytes)
//  [14] direction (1 = capture)       [15] frame_fmt (2 = S32_LE)  [17] rate
//  [18] stream_tag (lo16) | channels (hi16)   [20] host_period_bytes
enum { kPcmParamPhy = 8, kPcmParamPages = 9, kPcmParamSize = 10, kPcmParamTagCh = 18, kPcmParamPeriod = 20 };
