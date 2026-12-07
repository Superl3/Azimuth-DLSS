/* Shared between hooks.c and dlss.c. */
#pragma once
#include <windows.h>
#include <d3d12.h>
#include "sr_experiment.h"

void log_msg(const char *fmt, ...);

/* Legacy transition barrier issued through the unhooked ResourceBarrier. */
void hooks_transition(ID3D12GraphicsCommandList *cl, ID3D12Resource *r, D3D12_RESOURCE_STATES from,
                      D3D12_RESOURCE_STATES to);

/* dlss.c */
void dlss_init(ID3D12Device *device);
int dlss_enabled(void);
AzSRMode dlss_sr_mode(void);
void dlss_sr_note_swapchain(unsigned w, unsigned h);
int dlss_sr_jitter_size(unsigned w, unsigned h);
int dlss_sr_trace_only(void);
int dlss_sr_debug_mode(void);
int dlss_sr_preview_mode(void);
int dlss_sr_play_mode(void);
int hooks_sr_accept_profile(unsigned rw,unsigned rh,unsigned ow,unsigned oh);
int hooks_sr_managed_profile(unsigned w,unsigned h);
int dlss_sr_lod_bias(float *bias);
void hooks_lod_profile_report(unsigned rw,unsigned rh,unsigned ow,unsigned oh);
int dlss_sr_play_available(void);
void dlss_sr_play_disable(const char *reason);
void hooks_block_800_fg(void);
void dlss_sr_play_miss(void);
ID3D12Resource *hooks_preview_acquire_output(ID3D12GraphicsCommandList *cl,UINT w,UINT h);
void hooks_preview_finish_output(ID3D12Resource *out);
void hooks_nr_trace_begin(ID3D12GraphicsCommandList *wrapper,ID3D12GraphicsCommandList *native, ID3D12Resource *color, ID3D12Resource *depth, ID3D12Resource *motion, ID3D12Resource *output, int fresh);
void hooks_nr_trace_end(int ok);
void hooks_preview_record(ID3D12GraphicsCommandList *cl,ID3D12Resource *color,ID3D12Resource *depth,ID3D12Resource *motion,ID3D12Resource *out,D3D12_RESOURCE_STATES read_state,int reset,int jitter_used,float jx,float jy,int fresh_mv);
unsigned dlss_debug_ini_uint(const wchar_t *key,unsigned fallback);
ID3D12Resource *dlss_sr_route_output(void);
void dlss_sr_route_result(int displayed);
void dlss_toggle(void);
/* Owned launcher, non-jittered preview only. Hotkey thread publishes
   requests; Resolve owns temporal state. Epoch identifies SR work. */
int dlss_owned_runtime_supported(void);
void dlss_owned_request_sr(void);
int dlss_owned_apply_sr(void);
int dlss_owned_sr_active(void);
unsigned long dlss_owned_sr_epoch(void);
/* Jitter for the frame currently being recorded, in render pixels. Returns 0 when off. */
int dlss_jitter(float *x, float *y);
/* Runs DLAA on `color` in place (through an internal output texture and a copy).
   States are the resources' current legacy states; they are left unchanged. */
int dlss_run(ID3D12GraphicsCommandList *cl, ID3D12Resource *color, D3D12_RESOURCE_STATES color_state,
             ID3D12Resource *depth, D3D12_RESOURCE_STATES depth_state, ID3D12Resource *motion,
             D3D12_RESOURCE_STATES motion_state,
             AzSRSize resolve, int top_left, int fh2, int fresh_mv);
/* Updates temporal jitter/reset state after a DLAA attempt. */
void dlss_end_frame(int ran);
