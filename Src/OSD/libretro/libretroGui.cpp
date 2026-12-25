#include <algorithm>
#include "../../Pkgs/imgui/imgui.h"
#include "../../Pkgs/imgui/imgui_impl_opengl3.h"
#include "OSD/libretro/gl_api.h"
#include "libretroGui.h"

// ---------------------------------------------------------------------------
// In-game timing overlay
// ---------------------------------------------------------------------------

static bool s_overlayInitialized = false;

void Libretro_InitOverlay(const char* glslVersion)
{
    if (s_overlayInitialized) return;
    if (!ImGui::GetCurrentContext())
    {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::StyleColorsDark();
    }
    if (g_rhi)
    {
        unsigned char* pixels = nullptr;
        int width = 0, height = 0;
        ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
        g_rhi->ui_texture(RHI_UI_FONT, width, height, reinterpret_cast<const uint32_t*>(pixels));
    }
    else
        ImGui_ImplOpenGL3_Init(glslVersion);
    s_overlayInitialized = true;
}

void Libretro_ShutdownOverlay()
{
    if (!s_overlayInitialized) return;
    if (!g_rhi)
        ImGui_ImplOpenGL3_Shutdown();
    if (ImGui::GetCurrentContext())
        ImGui::DestroyContext();
    s_overlayInitialized = false;
}

static void DrawOverlayRhi(const ImDrawData* data)
{
    static_assert(sizeof(ImDrawVert) == sizeof(rhi_ui_vertex_t) && sizeof(ImDrawIdx) == sizeof(uint16_t),
                  "ImGui's vertices and indices are handed over as they are");
    const int width = static_cast<int>(data->DisplaySize.x);
    const int height = static_cast<int>(data->DisplaySize.y);

    for (const ImDrawList* list : data->CmdLists)
    {
        for (const ImDrawCmd& cmd : list->CmdBuffer)
        {
            const int x0 = std::max(0, static_cast<int>(cmd.ClipRect.x));
            const int y0 = std::max(0, static_cast<int>(cmd.ClipRect.y));
            const int x1 = std::min(width, static_cast<int>(cmd.ClipRect.z));
            const int y1 = std::min(height, static_cast<int>(cmd.ClipRect.w));
            rhi_ui_t ui;

            if (cmd.UserCallback || !cmd.ElemCount || x1 <= x0 || y1 <= y0)
                continue;
            ui.vertices = reinterpret_cast<const rhi_ui_vertex_t*>(list->VtxBuffer.Data + cmd.VtxOffset);
            ui.indices = list->IdxBuffer.Data + cmd.IdxOffset;
            ui.scale[0] = 1.0f / data->DisplaySize.x;
            ui.scale[1] = 1.0f / data->DisplaySize.y;
            ui.offset[0] = ui.offset[1] = 0.0f;
            ui.viewport = { 0, 0, width, height };
            ui.scissor = { x0, y0, x1 - x0, y1 - y0 };
            ui.vertex_count = list->VtxBuffer.Size - cmd.VtxOffset;
            ui.index_count = cmd.ElemCount;
            ui.texture = RHI_UI_FONT;
            ui.blend = true;
            g_rhi->ui_draw(&ui);
        }
    }
}

void Libretro_DrawTimingOverlay(const FrameTimings& t,
                                const LibretroFrontendTimings& frontend,
                                int displayW, int displayH,
                                double framesPerSecond, float gpuMs)
{
    if (!s_overlayInitialized) return;

    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2((float)displayW, (float)displayH);
    io.DeltaTime   = 1.0f / static_cast<float>(framesPerSecond);

    if (!g_rhi)
        ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();

    const float PAD = 8.0f;
    ImVec2 pos(PAD, PAD);
    ImGui::SetNextWindowPos(pos, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::SetNextWindowSize(ImVec2(260, 0), ImGuiCond_Always);
    ImGui::Begin("##timings", nullptr,
        ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
        ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);

    // Everything is relative to the time from one frame to the next, 100% is
    // all of it. Colour-code each row: green < warn, yellow < crit, red >= crit
    const auto row = [](const char* name, float percent, float warn, float crit) {
        const ImVec4 colour = percent >= crit ? ImVec4(1,0.3f,0.3f,1)
                            : percent >= warn ? ImVec4(1,1,0,1)
                                              : ImVec4(0.4f,1,0.4f,1);
        ImGui::TextColored(colour, "%s: %5.1f %%", name, percent);
    };
    const double scale = frontend.frameIntervalTicks ? 100.0 / (double)frontend.frameIntervalTicks : 0.0;

    ImGui::Text("Last frame (%% of a frame)");
    ImGui::Separator();

    row("PPC    ", (float)(t.ppcTicks * scale),    75.0f, 100.0f);
    row("Render ", (float)(t.renderTicks * scale), 75.0f, 100.0f);
    ImGui::Text("GPU    : %5.1f ms", gpuMs);   // from the GPU's own timer
    row("Sync   ", (float)(t.syncTicks * scale),   10.0f, 30.0f);
    row("Sound  ", (float)(t.sndTicks * scale),    60.0f, 100.0f);
    row("Total  ", (float)(t.frameTicks * scale),  75.0f, 100.0f);

    ImGui::Separator();
    ImGui::Text("61-frame averages");
    ImGui::Text("Engine       : %5.1f %%", frontend.engine);
    ImGui::Text("Audio/pacing : %5.1f %%", frontend.audioSubmit);
    ImGui::Text("Overlay      : %5.1f %%", frontend.overlay);
    ImGui::Text("Other        : %5.1f %%", frontend.other);
    ImGui::Text("Core         : %5.1f %%", frontend.core);
    ImGui::Text("Present      : %5.1f %%", frontend.present);
    ImGui::Text("retro_run    : %5.1f %%", frontend.retroRun);
    ImGui::Text("Worst        : %5.1f %%", frontend.worstRetroRun);
    ImGui::Text("Engine cap   : %5.2fx speed",
                frontend.engine > 0.0f ? 100.0f / frontend.engine : 0.0f);
    ImGui::Text("Callback cap : %5.2fx speed",
                frontend.retroRun > 0.0f ? 100.0f / frontend.retroRun : 0.0f);

    ImGui::End();
    ImGui::Render();
    if (g_rhi)
        DrawOverlayRhi(ImGui::GetDrawData());
    else
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}