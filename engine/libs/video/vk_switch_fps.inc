/* One display-resolution triangle in the upper left. No guest descriptors or staging allocations. */
#include <hz_build.h>
#include <hz_fps_hud.h>
#include <hz_menu.h>

enum { HUD_CELL_WIDTH = 12, HUD_CELL_HEIGHT = 18, HUD_COLUMNS = 36 };
static const char hud_alphabet[] = " 0123456789.hz-BASEOTLFP";
static const VkRect2D hud_rect = {{0,0}, {HUD_COLUMNS * HUD_CELL_WIDTH, HUD_CELL_HEIGHT}};
static const char hud_fragment[] =
    "#version 450\n"
    "layout(push_constant) uniform Text { uint letters[9]; } text;"
    "layout(location=0) out vec4 color;"
    // Five bits per row, top to bottom. The first word holds four rows, the second three.
    "const uvec2 font[] = uvec2[]("
    "uvec2(0x00000u,0x0000u)," /*   */
    "uvec2(0xace2eu,0x3a39u)," /* 0 */
    "uvec2(0x21184u,0x3884u)," /* 1 */
    "uvec2(0x1062eu,0x7d04u)," /* 2 */
    "uvec2(0x7043eu,0x7821u)," /* 3 */
    "uvec2(0x928c2u,0x085fu)," /* 4 */
    "uvec2(0xf421fu,0x7821u)," /* 5 */
    "uvec2(0xf420eu,0x3a31u)," /* 6 */
    "uvec2(0x2083fu,0x2108u)," /* 7 */
    "uvec2(0x7462eu,0x3a31u)," /* 8 */
    "uvec2(0x7c62eu,0x3821u)," /* 9 */
    "uvec2(0x00000u,0x1000u)," /* . */
    "uvec2(0xcda10u,0x4631u)," /* h */
    "uvec2(0x17c00u,0x7d04u)," /* z */
    "uvec2(0x70000u,0x0000u)," /* - */
    "uvec2(0xf463eu,0x7a31u)," /* B */
    "uvec2(0xfc62eu,0x4631u)," /* A */
    "uvec2(0x7420fu,0x7821u)," /* S */
    "uvec2(0xf421fu,0x7e10u)," /* E */
    "uvec2(0x8c62eu,0x3a31u)," /* O */
    "uvec2(0x2109fu,0x1084u)," /* T */
    "uvec2(0x84210u,0x7e10u)," /* L */
    "uvec2(0xf421fu,0x4210u)," /* F */
    "uvec2(0xf463eu,0x4210u));" /* P */
    "void main() {"
    "  ivec2 p = ivec2(gl_FragCoord.xy); uint cell = uint(p.x / 12);"
    "  uint glyph = (text.letters[cell / 4u] >> ((cell % 4u) * 8u)) & 255u;"
    "  int x = (p.x % 12) / 2; int y = (p.y - 2) / 2;"
    "  bool ink = false;"
    "  if (x < 5 && p.y >= 2 && y < 7) {"
    "    uint bits = font[glyph][y / 4];"
    "    ink = ((bits >> uint((y % 4) * 5 + 4 - x)) & 1u) != 0u;"
    "  }"
    "  color = vec4(vec3(ink ? 0.96 : 0.12), 1.0);"
    "}";

/* The graphics menu (hz_menu.c): one draw per text line, the line's letters (ASCII 32..95 as 0..63) in the
 * push constants with its origin, style and pixel scale. 5x7 letters in 6x10 cells, each pixel scale^2. */
static const char menu_fragment[] =
    "#version 450\n"
    /* uvec4s: the same 16-byte stride under any block layout; no array is indexed by a variable anywhere
     * (a 64-entry constant table read with one came out as scrambled letters on the Switch 2 driver) */
    "layout(push_constant) uniform Line { uvec4 l0; uvec4 l1; uvec4 l2; uvec4 info; } line;"
    "layout(location=0) out vec4 color;"
    "uvec2 glyph(uint g) {"
    "  switch (g) {"
    "case 1u: return uvec2(0x21084u,0x1004u);"
    "case 2u: return uvec2(0x0014au,0x0000u);"
    "case 3u: return uvec2(0x52beau,0x2beau);"
    "case 4u: return uvec2(0x751e4u,0x13c5u);"
    "case 5u: return uvec2(0x20b38u,0x0e68u);"
    "case 6u: return uvec2(0x45288u,0x3655u);"
    "case 7u: return uvec2(0x00084u,0x0000u);"
    "case 8u: return uvec2(0x42082u,0x0888u);"
    "case 9u: return uvec2(0x10888u,0x2082u);"
    "case 10u: return uvec2(0x75480u,0x0095u);"
    "case 11u: return uvec2(0xf9080u,0x0084u);"
    "case 12u: return uvec2(0x00000u,0x2084u);"
    "case 13u: return uvec2(0xf8000u,0x0000u);"
    "case 14u: return uvec2(0x00000u,0x3180u);"
    "case 15u: return uvec2(0x20820u,0x0208u);"
    "case 16u: return uvec2(0xace2eu,0x3a39u);"
    "case 17u: return uvec2(0x21184u,0x3884u);"
    "case 18u: return uvec2(0x1062eu,0x7d04u);"
    "case 19u: return uvec2(0x1105fu,0x3a21u);"
    "case 20u: return uvec2(0x928c2u,0x085fu);"
    "case 21u: return uvec2(0x0fa1fu,0x3a21u);"
    "case 22u: return uvec2(0xf4106u,0x3a31u);"
    "case 23u: return uvec2(0x2083fu,0x2108u);"
    "case 24u: return uvec2(0x7462eu,0x3a31u);"
    "case 25u: return uvec2(0x7c62eu,0x3041u);"
    "case 26u: return uvec2(0x03180u,0x018cu);"
    "case 27u: return uvec2(0x03180u,0x208cu);"
    "case 28u: return uvec2(0x82082u,0x0888u);"
    "case 29u: return uvec2(0x07c00u,0x001fu);"
    "case 30u: return uvec2(0x08888u,0x2082u);"
    "case 31u: return uvec2(0x1062eu,0x1004u);"
    "case 32u: return uvec2(0x6862eu,0x3ab5u);"
    "case 33u: return uvec2(0xfc62eu,0x4631u);"
    "case 34u: return uvec2(0xf463eu,0x7a31u);"
    "case 35u: return uvec2(0x8422eu,0x3a30u);"
    "case 36u: return uvec2(0x8c65cu,0x7251u);"
    "case 37u: return uvec2(0xf421fu,0x7e10u);"
    "case 38u: return uvec2(0xf421fu,0x4210u);"
    "case 39u: return uvec2(0xbc22eu,0x3e31u);"
    "case 40u: return uvec2(0xfc631u,0x4631u);"
    "case 41u: return uvec2(0x2108eu,0x3884u);"
    "case 42u: return uvec2(0x10847u,0x3242u);"
    "case 43u: return uvec2(0xc5251u,0x4654u);"
    "case 44u: return uvec2(0x84210u,0x7e10u);"
    "case 45u: return uvec2(0xad771u,0x4631u);"
    "case 46u: return uvec2(0xae631u,0x4633u);"
    "case 47u: return uvec2(0x8c62eu,0x3a31u);"
    "case 48u: return uvec2(0xf463eu,0x4210u);"
    "case 49u: return uvec2(0x8c62eu,0x3655u);"
    "case 50u: return uvec2(0xf463eu,0x4654u);"
    "case 51u: return uvec2(0x7420fu,0x7821u);"
    "case 52u: return uvec2(0x2109fu,0x1084u);"
    "case 53u: return uvec2(0x8c631u,0x3a31u);"
    "case 54u: return uvec2(0x8c631u,0x1151u);"
    "case 55u: return uvec2(0xac631u,0x2ab5u);"
    "case 56u: return uvec2(0x22a31u,0x462au);"
    "case 57u: return uvec2(0x22a31u,0x1084u);"
    "case 58u: return uvec2(0x2083fu,0x7e08u);"
    "case 59u: return uvec2(0x4210eu,0x3908u);"
    "case 60u: return uvec2(0x22200u,0x0022u);"
    "case 61u: return uvec2(0x1084eu,0x3842u);"
    "case 62u: return uvec2(0x04544u,0x0000u);"
    "case 63u: return uvec2(0x00000u,0x7c00u);"
    "  }"
    "  return uvec2(0u);"
    "}"
    "uint pick(uvec4 v, uint k) { return k == 0u ? v.x : k == 1u ? v.y : k == 2u ? v.z : v.w; }"
    "void main() {"
    "  ivec2 p = ivec2(gl_FragCoord.xy) - ivec2(int(line.info.x & 0xffffu), int(line.info.x >> 16));"
    "  int s = int((line.info.y >> 8) & 255u); uint st = line.info.y & 255u; int cw = 6 * s;"
    "  bool ink = false;"
    "  if (p.x >= 0 && p.y >= 0 && s > 0) {"
    "    uint cell = uint(p.x / cw);"
    "    if (cell < 48u) {"
    "      uvec4 v = cell < 16u ? line.l0 : cell < 32u ? line.l1 : line.l2;"
    "      uint word = pick(v, (cell / 4u) % 4u);"
    "      uint g = (word >> ((cell % 4u) * 8u)) & 255u;"
    "      int x = (p.x % cw) / s; int y = p.y / s - 1;"
    "      if (x < 5 && y >= 0 && y < 7) {"
    "        uvec2 b = glyph(g);"
    "        uint bits = y < 4 ? b.x : b.y;"
    "        ink = ((bits >> uint((y % 4) * 5 + 4 - x)) & 1u) != 0u;"
    "      }"
    "    }"
    "  }"
    "  vec3 bg = vec3(0.06, 0.07, 0.09), fg = vec3(0.86);"
    "  if (st == 1u) fg = vec3(0.45, 0.70, 1.0);"
    "  else if (st == 2u) { bg = vec3(0.16, 0.30, 0.58); fg = vec3(1.0); }"
    "  else if (st == 3u) { bg = vec3(0.34, 0.24, 0.04); fg = vec3(1.0, 0.86, 0.25); }"
    "  else if (st == 4u) { bg = vec3(0.15, 0.15, 0.22); fg = vec3(1.0); }"
    "  else if (st == 5u) fg = vec3(0.62, 0.64, 0.70);"
    "  color = vec4(ink ? fg : bg, 1.0);"
    "}";

static VkShaderModule vk_pass_module(const char*, int, const char*);
static VkResult vk_fullscreen_pipeline(VkShaderModule, VkShaderModule, VkPipelineLayout,
                                       VkRenderPass, u32, VkPipeline*);
static VkFramebuffer vk_pass_framebuffer(VkRenderPass, const VkImageView*, u32, u32, u32);
static struct {
    VkRenderPass pass;
    VkPipelineLayout layout;
    VkPipeline pipeline;
    VkPipelineLayout menu_layout;
    VkPipeline menu_pipeline;
    hz_menu_view menu;
    VkImageView views[8];
    VkFramebuffer frames[8];
    hz_fps_window rate;
    uint32_t packed[HUD_COLUMNS / 4];
} fps_hud;

static void vk_fps_hud_drop(void)
{
    for (size_t i = 0; i < 8; ++i) {
        if (fps_hud.frames[i]) pvkDestroyFramebuffer(s_vk.device, fps_hud.frames[i], NULL);
        if (fps_hud.views[i]) pvkDestroyImageView(s_vk.device, fps_hud.views[i], NULL);
    }
    if (fps_hud.pipeline) pvkDestroyPipeline(s_vk.device, fps_hud.pipeline, NULL);
    if (fps_hud.menu_pipeline) pvkDestroyPipeline(s_vk.device, fps_hud.menu_pipeline, NULL);
    if (fps_hud.menu_layout) pvkDestroyPipelineLayout(s_vk.device, fps_hud.menu_layout, NULL);
    if (fps_hud.layout) pvkDestroyPipelineLayout(s_vk.device, fps_hud.layout, NULL);
    if (fps_hud.pass) pvkDestroyRenderPass(s_vk.device, fps_hud.pass, NULL);
    memset(&fps_hud, 0, sizeof fps_hud);
}

static VkExtent2D vk_fps_hud_init(VkFormat format, VkExtent2D extent, VkImageUsageFlags usage)
{
    const char *setting = getenv("HZ_FPS_HUD");
    const int hud_hidden = setting && !strcmp(setting, "0");
    if (!(usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) ||
        extent.width < hud_rect.extent.width || extent.height < hud_rect.extent.height)
        return (VkExtent2D){0};
    VkAttachmentDescription attachment = {.format = format, .samples = VK_SAMPLE_COUNT_1_BIT,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, .stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE,
        .initialLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, .finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR};
    VkAttachmentReference slot = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass = {.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS,
        .colorAttachmentCount = 1, .pColorAttachments = &slot};
    VkSubpassDependency deps[2] = {
        {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
         VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
        {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0, 0},
    };
    VkRenderPassCreateInfo rp = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,
        .attachmentCount = 1, .pAttachments = &attachment, .subpassCount = 1, .pSubpasses = &subpass,
        .dependencyCount = 2, .pDependencies = deps};
    if (pvkCreateRenderPass(s_vk.device, &rp, NULL, &fps_hud.pass) != VK_SUCCESS) goto failed;
    VkPushConstantRange push = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof fps_hud.packed};
    VkPipelineLayoutCreateInfo layout = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .pushConstantRangeCount = 1, .pPushConstantRanges = &push};
    if (pvkCreatePipelineLayout(s_vk.device, &layout, NULL, &fps_hud.layout) != VK_SUCCESS) goto failed;
    VkShaderModule vs = vk_pass_module(kVkPassVS, RSX_SHADER_STAGE_VERTEX, "FPS HUD vertex");
    VkShaderModule fs = vk_pass_module(hud_fragment, RSX_SHADER_STAGE_FRAGMENT, "FPS HUD fragment");
    VkResult result = vs && fs ? vk_fullscreen_pipeline(vs, fs, fps_hud.layout, fps_hud.pass, 1, &fps_hud.pipeline)
                              : VK_ERROR_INITIALIZATION_FAILED;
    if (vs) pvkDestroyShaderModule(s_vk.device, vs, NULL);
    if (fs) pvkDestroyShaderModule(s_vk.device, fs, NULL);
    if (result != VK_SUCCESS) goto failed;
    {   /* the graphics menu (hz_menu.h): its own push constants (48 letters, origin, style) */
        VkPushConstantRange mpush = {VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16 * sizeof(uint32_t)};
        VkPipelineLayoutCreateInfo ml = {.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
            .pushConstantRangeCount = 1, .pPushConstantRanges = &mpush};
        VkShaderModule mvs = VK_NULL_HANDLE, mfs = VK_NULL_HANDLE;
        if (pvkCreatePipelineLayout(s_vk.device, &ml, NULL, &fps_hud.menu_layout) == VK_SUCCESS) {
            mvs = vk_pass_module(kVkPassVS, RSX_SHADER_STAGE_VERTEX, "menu vertex");
            mfs = vk_pass_module(menu_fragment, RSX_SHADER_STAGE_FRAGMENT, "menu fragment");
            if (!mvs || !mfs || vk_fullscreen_pipeline(mvs, mfs, fps_hud.menu_layout, fps_hud.pass, 1,
                                                       &fps_hud.menu_pipeline) != VK_SUCCESS) {
                fps_hud.menu_pipeline = VK_NULL_HANDLE;
                VK_LOG("graphics menu unavailable: its pipeline failed\n");
            }
        }
        if (mvs) pvkDestroyShaderModule(s_vk.device, mvs, NULL);
        if (mfs) pvkDestroyShaderModule(s_vk.device, mfs, NULL);
    }
    for (u32 i = 0; i < s_vk.sc_count; ++i) {
        VkImageViewCreateInfo view = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
            .image = s_vk.sc_images[i], .viewType = VK_IMAGE_VIEW_TYPE_2D, .format = format,
            .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        if (pvkCreateImageView(s_vk.device, &view, NULL, &fps_hud.views[i]) != VK_SUCCESS) goto failed;
        fps_hud.frames[i] = vk_pass_framebuffer(fps_hud.pass, &fps_hud.views[i], 1, extent.width, extent.height);
        if (!fps_hud.frames[i]) goto failed;
    }
    VK_LOG("FPS HUD %s (%ux%u), graphics menu %s\n", hud_hidden ? "hidden" : "active", hud_rect.extent.width,
           hud_rect.extent.height, fps_hud.menu_pipeline ? "ready" : "unavailable");
    return hud_hidden ? (VkExtent2D){0} : hud_rect.extent;
failed:
    VK_LOG("FPS HUD unavailable for this swapchain\n");
    vk_fps_hud_drop();
    return (VkExtent2D){0};
}

static int vk_fps_hud_record(VkCommandBuffer cmd, u32 index)
{
    if (!fps_hud.pipeline) return 0;
    const int show_hud = hz_menu_hud_on();
    const int show_menu = fps_hud.menu_pipeline && hz_menu_copy(&fps_hud.menu) && fps_hud.menu.rows > 0;
    if (!show_hud && !show_menu) return 0;
    hz_fps_window *w = &fps_hud.rate;
    if (hz_fps_update(w, ps3_ft_now(), hz_guest_frame_count(), hz_output_frame_count())) {
        char text[HUD_COLUMNS + 1];
        if (w->valid)
            snprintf(text, sizeof text, " %s BASE %u.%u TOTAL %u.%u FPS ", HZ_VERSION,
                     w->base_tenths / 10, w->base_tenths % 10, w->output_tenths / 10, w->output_tenths % 10);
        else
            snprintf(text, sizeof text, " %s BASE -- TOTAL -- FPS ", HZ_VERSION);
        static unsigned announced;
        if (announced < 3) { VK_LOG("FPS HUD%s\n", text); ++announced; }
        memset(fps_hud.packed, 0, sizeof fps_hud.packed);
        for (unsigned i = 0; text[i]; ++i) {
            const char *glyph = strchr(hud_alphabet, text[i]);
            if (glyph) fps_hud.packed[i / 4] |= (uint32_t)(glyph - hud_alphabet) << (8 * (i % 4));
        }
    }
    const VkExtent2D ext = s_vk.sc_extent;
    const VkRect2D whole = {{0, 0}, ext};
    VkRenderPassBeginInfo begin = {.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass = fps_hud.pass, .framebuffer = fps_hud.frames[index], .renderArea = show_menu ? whole : hud_rect};
    pvkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
    if (show_hud) {
        VkViewport vp = {0, 0, hud_rect.extent.width, hud_rect.extent.height, 0, 1};
        pvkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fps_hud.pipeline);
        pvkCmdSetViewport(cmd, 0, 1, &vp);
        pvkCmdSetScissor(cmd, 0, 1, &hud_rect);
        pvkCmdPushConstants(cmd, fps_hud.layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof fps_hud.packed, fps_hud.packed);
        pvkCmdDraw(cmd, 3, 1, 0, 0);
    }
    if (show_menu) {   /* a panel in the middle of the screen, one draw per line */
        const hz_menu_view *m = &fps_hud.menu;
        const u32 scale = ext.height >= 1000 ? 3u : 2u;
        const u32 cell_w = 6u * scale, row_h = 10u * scale, pad = 2u * scale;
        const u32 width = HZ_MENU_COLS * cell_w + 2u * pad, height = (u32)m->rows * row_h + 2u * pad;
        if (width <= ext.width && height <= ext.height) {
            const u32 x0 = (ext.width - width) / 2u, y0 = (ext.height - height) / 2u;
            pvkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fps_hud.menu_pipeline);
            for (int r = -1; r <= m->rows; ++r) {
                uint32_t pc[16] = {0};
                /* rows -1 and rows: the panel's top and bottom margins, drawn as empty lines */
                const u32 top = r < 0 ? y0 : r == m->rows ? y0 + pad + (u32)m->rows * row_h : y0 + pad + (u32)r * row_h;
                const u32 h = (r < 0 || r == m->rows) ? pad : row_h;
                if (r >= 0 && r < m->rows) {
                    for (u32 i = 0; i < HZ_MENU_COLS && m->text[r][i]; ++i) {
                        const unsigned char ch = (unsigned char)m->text[r][i];
                        const u32 g = ch >= 32 && ch < 96 ? ch - 32u : 0u;
                        pc[i / 4] |= g << (8 * (i % 4));
                    }
                }
                pc[12] = (x0 + pad) | ((top) << 16);
                pc[13] = (r >= 0 && r < m->rows ? m->style[r] : 0u) | (scale << 8);
                VkViewport vp = {(float)x0, (float)top, (float)width, (float)h, 0, 1};
                VkRect2D sc = {{(int32_t)x0, (int32_t)top}, {width, h}};
                pvkCmdSetViewport(cmd, 0, 1, &vp);
                pvkCmdSetScissor(cmd, 0, 1, &sc);
                pvkCmdPushConstants(cmd, fps_hud.menu_layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof pc, pc);
                pvkCmdDraw(cmd, 3, 1, 0, 0);
            }
        }
    }
    pvkCmdEndRenderPass(cmd);
    return 1;
}
