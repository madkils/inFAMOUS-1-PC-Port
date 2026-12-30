/* [up] AMD FSR 3.1 / 4 upscaling through AMD's FSR API (vk_ffxup.cpp): the C side. Without the FidelityFX
 * SDK in deps/ (CMake: PS3RECOMP_FFXUP) or off Windows the functions are stubs (vk_ffxup_wanted() is 0). */
#ifndef PS3RECOMP_VK_FFXUP_H
#define PS3RECOMP_VK_FFXUP_H
#include "vk_dlss.h"   /* vk_dlss_image: the same image description */
#ifdef __cplusplus
extern "C" {
#endif

int  vk_ffxup_wanted(void);           /* AMD's DLLs beside the exe (before vkCreateDevice: fp16/wave64 features) */
int  vk_ffxup_init(VkPhysicalDevice phys, VkDevice dev, PFN_vkGetDeviceProcAddr gdpa);   /* after it: 1 = loaded */
int  vk_ffxup_ready(void);            /* loaded and not failed */
const char* vk_ffxup_version(void);   /* the provider in use ("FSR 3.1.6", ...) once a frame ran, else NULL */
/* One frame: colour/depth/vectors/reactive (may be NULL) at the render size, out (storage, GENERAL) at the
 * display size; jitter in render pixels; camera near/far and vertical fov (radians). 1 when out was written. */
int  vk_ffxup_evaluate(VkCommandBuffer cmd, const vk_dlss_image* color, const vk_dlss_image* depth,
                       const vk_dlss_image* mv, const vk_dlss_image* react, const vk_dlss_image* out,
                       float jx, float jy, int reset, float frame_ms, float cam_near, float cam_far, float fov_y);
void vk_ffxup_shutdown(void);
/* [drs] the largest render size of the session: the context is made for it, smaller inputs cost nothing */
void vk_ffxup_set_max(uint32_t w, uint32_t h);

/* AMD's own dials, for all the frames from now on; a name that is not one of kDial (vk_ffxup.cpp) gives 0. v < -9: AMD's value again.
 * In the game: PS3RECOMP_FFX_TUNE=<name>=<value>[,...] */
int vk_ffxup_tune(const char* name, float v);

/* [fg] AMD FSR 3 frame generation (PS3RECOMP_FRAMEGEN=1; amd_fidelityfx_framegeneration_vk.dll beside the exe):
 * AMD's own swapchain in place of ours shows a made frame between two of the game's and paces the two. */
typedef struct {
    VkSwapchainKHR sc;
    PFN_vkGetSwapchainImagesKHR images;
    PFN_vkAcquireNextImageKHR acquire;
    PFN_vkQueuePresentKHR present;
} vk_fg_swapchain;
int  vk_fg_possible(void);   /* the DLLs are there: before vkCreateDevice (three more queues, timeline semaphores) */
int  vk_fg_async(void);   /* PS3RECOMP_FG_ASYNC: 0 = generation on the game queue (default), 1 = beside it, 2 = on a compute-only family */
extern uint32_t g_fg_async_family;   /* the family of q[3], 0xFFFFFFFF = the game's */
int  vk_fg_create(const VkSwapchainCreateInfoKHR* ci, const VkQueue q[4], uint32_t family, vk_fg_swapchain* out);  /* 1 = made */
void vk_fg_destroy(void);    /* its swapchain too; nothing of it may be in use */
VkResult vk_fg_idle(VkDevice d, PFN_vkDeviceWaitIdle real);   /* vkDeviceWaitIdle with AMD's threads off the queues */
void vk_fg_wait(void);       /* until its presents are done (before vkDeviceWaitIdle) */
int  vk_fg_active(void);
/* the scene of the frame being recorded (before its present). pose: position, up, right, forward */
int  vk_fg_prepare(VkCommandBuffer cmd, const vk_dlss_image* depth, const vk_dlss_image* mv, const vk_dlss_image* hudless,
                   float jx, float jy, int reset, float ms, float cam_near, float cam_far, float fov_y, const float pose[12]);
void vk_fg_configure(void);  /* right before vkQueuePresentKHR */
double vk_fg_shown_fps(void);   /* frames shown a second, made ones included (0 = no frame generation now) */

#ifdef __cplusplus
}
#endif
#endif
