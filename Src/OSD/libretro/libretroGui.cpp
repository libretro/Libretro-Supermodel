#include "OSD/libretro/gl_api.h"
#include "libretroGui.h"
#include "../../Pkgs/imgui/imgui.h"
#include "../../Pkgs/imgui/imgui_impl_opengl3.h"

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
    ImGui_ImplOpenGL3_Init(glslVersion);
    s_overlayInitialized = true;
}

void Libretro_ShutdownOverlay()
{
    if (!s_overlayInitialized) return;
    ImGui_ImplOpenGL3_Shutdown();
    if (ImGui::GetCurrentContext())
        ImGui::DestroyContext();
    s_overlayInitialized = false;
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
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}