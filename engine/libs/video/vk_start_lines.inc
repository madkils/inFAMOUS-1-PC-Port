/* vk_start_lines.inc -- the log's first lines about the picture (included by rsx_vulkan_backend.c): the graphics cards, the driver in the
 * words of its maker, the screen. They go on where runtime/diag/ps3_start_block.c stops, with the same "[port]". */

/* "NVIDIA 610.88", "AMD proprietary driver 26.6.1 (LLPC)", "radv Mesa 24.1.0": the driver's own words where it has them
 * (Vulkan 1.2, VK_KHR_driver_properties; *dr is filled then and 1 returned), else its number taken apart the way its maker does. */
static int vk_driver_text(VkPhysicalDevice pd, const VkPhysicalDeviceProperties* p, VkPhysicalDeviceDriverPropertiesKHR* dr, char* to, size_t size)
{
    PFN_vkGetPhysicalDeviceProperties2KHR gp2 = (PFN_vkGetPhysicalDeviceProperties2KHR)
        pvkGetInstanceProcAddr(s_vk.instance, "vkGetPhysicalDeviceProperties2KHR");
    if (!gp2) gp2 = (PFN_vkGetPhysicalDeviceProperties2KHR)
        pvkGetInstanceProcAddr(s_vk.instance, "vkGetPhysicalDeviceProperties2");
    memset(dr, 0, sizeof *dr);
    dr->sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES_KHR;
    const unsigned v = p->driverVersion;
    if (gp2 && vk_has_device_extension(pd, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME)) {
        VkPhysicalDeviceProperties2KHR p2 = { .sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2_KHR, .pNext = dr };
        gp2(pd, &p2);
        dr->pNext = NULL;
        snprintf(to, size, "%s %s (0x%08x)", dr->driverName, dr->driverInfo, v);
        return 1;
    }
    if (p->vendorID == 0x10DEu) snprintf(to, size, "NVIDIA %u.%02u (0x%08x)", v >> 22, (v >> 14) & 0xffu, v);
#ifdef _WIN32
    else if (p->vendorID == 0x8086u) snprintf(to, size, "Intel %u.%u (0x%08x)", v >> 14, v & 0x3fffu, v);
#endif
    else snprintf(to, size, "version %u.%u.%u (0x%08x)", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v), VK_API_VERSION_PATCH(v), v);
    return 0;
}

/* Every card of this PC by its place in the list (PS3RECOMP_VK_DEVICE takes that number); `used`: the chosen one, -1 = none.
 * tools/report_linux.py reads the line of the chosen one. */
static void vk_start_cards(const VkPhysicalDevice* devs, u32 n, int used)
{
    static const char* const kind[] = { "of an unknown kind", "part of the processor", "a card of its own", "a virtual one", "a program on the processor, no card" };
    for (u32 i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        VkPhysicalDeviceDriverPropertiesKHR dr;
        char driver[600];
        u32 fam;
        pvkGetPhysicalDeviceProperties(devs[i], &p);
        const int have = vk_driver_text(devs[i], &p, &dr, driver, sizeof driver);
        if ((int)i == used) {            /* (#201) for the log and the message box when the driver stops, and vk_driver_check */
            snprintf(s_lost.gpu, sizeof s_lost.gpu, "%s", p.deviceName);
            snprintf(s_lost.drv, sizeof s_lost.drv, "%s", driver);
            s_lost.props = dr;
            s_lost.have_props = have;
        }
        const char* const not_ours = vk_find_graphics_queue(devs[i], &fam) ? (s_vk.windowed ? ", cannot show a picture in the window" : ", cannot draw")
                                   : s_vk.windowed && !vk_has_device_extension(devs[i], VK_KHR_SWAPCHAIN_EXTENSION_NAME) ? ", cannot show a picture in the window" : "";
        fprintf(stderr, "[port] graphics card %u%s: %s, %s, %u MB of %s memory, Vulkan %u.%u.%u%s\n", i, (int)i == used ? " (in use)" : "", p.deviceName,
                kind[(u32)p.deviceType < 5u ? p.deviceType : 0], vk_device_own_mb(devs[i]), p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? "its own" : "shared",
                VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion), not_ours);
        fprintf(stderr, "[port] graphics card %u's driver: %s\n", i, driver);
    }
}

/* The screen the window is on, once the window is there. */
static void vk_start_screen(void)
{
    const SDL_DisplayID d = s_vk.window ? SDL_GetDisplayForWindow(s_vk.window) : 0;
    const SDL_DisplayMode* const m = d ? SDL_GetCurrentDisplayMode(d) : NULL;
    int screens = 0, w = 0, h = 0;
    SDL_free(SDL_GetDisplays(&screens));
    if (!m) { fprintf(stderr, "[port] screen: not known (%s)\n", SDL_GetError()); return; }
    SDL_GetWindowSizeInPixels(s_vk.window, &w, &h);
    const float dense = m->pixel_density > 0.0f ? m->pixel_density : 1.0f;
    fprintf(stderr, "[port] screen: %.0fx%.0f at %.2f Hz, scaled to %.0f %%, HDR %s; %d screen%s; the window %dx%d%s (%s)\n", m->w * dense, m->h * dense, m->refresh_rate,
            100.0f * SDL_GetDisplayContentScale(d), SDL_GetBooleanProperty(SDL_GetDisplayProperties(d), SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN, false) ? "on" : "off",
            screens, screens == 1 ? "" : "s", w, h, SDL_GetWindowFlags(s_vk.window) & SDL_WINDOW_FULLSCREEN ? ", fullscreen" : "", SDL_GetCurrentVideoDriver());
}
