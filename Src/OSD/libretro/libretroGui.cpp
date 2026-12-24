#include <GL/glew.h>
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

    // Colour-code each row: green < threshold, yellow < 2×, red >= 2×
    auto coloured = [](UINT32 ms, UINT32 warn, UINT32 crit) {
        if      (ms >= crit) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1,0.3f,0.3f,1));
        else if (ms >= warn) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1,1,0,1));
        else                 ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.4f,1,0.4f,1));
    };

    ImGui::Text("Frame  timing (ms)");
    ImGui::Separator();

    coloured(t.ppcTicks,    20, 34); ImGui::Text("PPC    : %3u ms", t.ppcTicks);    ImGui::PopStyleColor();
    coloured(t.renderTicks, 20, 34); ImGui::Text("Render : %3u ms", t.renderTicks); ImGui::PopStyleColor();
    coloured((UINT32)gpuMs, 20, 34); ImGui::Text("GPU    : %5.1f ms", gpuMs);       ImGui::PopStyleColor();
    coloured(t.syncTicks,    2,  5); ImGui::Text("Sync   : %3u ms", t.syncTicks);   ImGui::PopStyleColor();
    coloured(t.sndTicks,    10, 20); ImGui::Text("Sound  : %3u ms", t.sndTicks);    ImGui::PopStyleColor();
    coloured(t.frameTicks,  20, 34); ImGui::Text("Total  : %3u ms", t.frameTicks);  ImGui::PopStyleColor();

    ImGui::Separator();
    ImGui::Text("61-frame averages");
    ImGui::Text("Engine       : %5.1f ms", frontend.engineMs);
    ImGui::Text("Audio/pacing : %5.1f ms", frontend.audioSubmitMs);
    ImGui::Text("Overlay      : %5.1f ms", frontend.overlayMs);
    ImGui::Text("Other        : %5.1f ms", frontend.otherMs);
    ImGui::Text("Core         : %5.1f ms", frontend.coreMs);
    ImGui::Text("Present      : %5.1f ms", frontend.presentMs);
    ImGui::Text("retro_run    : %5.1f ms", frontend.retroRunMs);
    ImGui::Text("Worst        : %5.1f ms", frontend.worstRetroRunMs);
    ImGui::Text("Actual       : %5.1f FPS", frontend.actualFps);
    ImGui::Text("Engine cap   : %5.1f FPS",
                frontend.engineMs > 0.0f ? 1000.0f / frontend.engineMs : 0.0f);
    ImGui::Text("Callback cap : %5.1f FPS",
                frontend.retroRunMs > 0.0f ? 1000.0f / frontend.retroRunMs : 0.0f);

    ImGui::End();
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}