#include <iostream>
#include <new>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <string>
#include <memory>
#include <vector>
#include <algorithm>
#include <features/features_cpu.h>
#include <file/file_path.h>
#include <streams/file_stream.h>
#include "OSD/libretro/gl_api.h"
#if !defined(ANDROID) && !defined(CORE_GLES)
#include <glsym/rglgen.h>
#endif
#include <libretro.h>
#include "Inputs/Inputs.h"


#include "Supermodel.h"
#include "OSD/libretro/CoreOptionsTypes.h"
#include "Util/Config.h"
#include "GameLoader.h"
#include "libretro_cbs.h"
#include "Graphics/Legacy3D/Legacy3D.h"
#include "Graphics/New3D/New3D.h"
#include "Graphics/RHI/rhi.h"
#include "Model3/IEmulator.h"
#include "Model3/Model3.h"
#include "OSD/Audio.h"
#include "Graphics/Render2D.h"
#include "Util/BMPFile.h"
#include "libretroCrosshair.h"
#include "LibretroWrapper.h"
#include "libretroGui.h"
#include "libretroConfig.h"
#include "CoreOptionsTypes.h"
#include "BundledGamesXml.h"
#include "BundledSupermodelIni.h"

extern retro_environment_t environ_cb;
extern retro_log_printf_t log_cb;  // defined in libretro.cpp

#ifdef ANDROID
#include <android/log.h>
#endif
#define LOG_TAG "SupermodelCore"

// --- Everything the emulator logs goes to the frontend's log ---
static void LogToFrontend(enum log_level level, const char *fmt, va_list args)
{
    char buf[2048];

    vsnprintf(buf, sizeof(buf), fmt, args);
#ifdef ANDROID
    __android_log_write(level == LOG_LEVEL_ERROR ? ANDROID_LOG_ERROR
                        : level == LOG_LEVEL_INFO ? ANDROID_LOG_INFO : ANDROID_LOG_DEBUG,
                        LOG_TAG, buf);
#endif
    if (!log_cb)
        return;
    if (level == LOG_LEVEL_DEBUG)
        log_cb(RETRO_LOG_DEBUG, "%s", buf);
    else
        log_cb(level == LOG_LEVEL_ERROR ? RETRO_LOG_ERROR : RETRO_LOG_INFO, "%s\n", buf);
}

/******************************************************************************
 Global Run-time Config
******************************************************************************/

std::string LibretroWrapper::s_analysisPath;
std::string LibretroWrapper::s_configFilePath;
std::string LibretroWrapper::s_gameXMLFilePath;
std::string LibretroWrapper::s_musicXMLFilePath;
std::string LibretroWrapper::s_savePath;
std::string LibretroWrapper::s_assetsPath;

static config_t s_runtime_config;
static LibretroWrapper* g_ctx = nullptr;


/*
 * Crosshair stuff
 */
static CCrosshair* s_crosshair = nullptr;

#ifdef ANDROID
#define ALOG(...) __android_log_print(ANDROID_LOG_INFO, "SupermodelCore", __VA_ARGS__)
#else
#define ALOG(...)
#endif

LibretroWrapper::LibretroWrapper() :
    xOffset(0), yOffset(0), xRes(800), yRes(600),
    totalXRes(800), totalYRes(600), aaValue(0), CRTcolors(CRTcolor::None),
    upscaleMode(UpscaleMode::Bilinear)
{
      g_ctx = this;
}

LibretroWrapper::~LibretroWrapper() {}

FrameTimings LibretroWrapper::GetTimings() const
{
    if (Model3) return static_cast<CModel3*>(Model3)->GetTimings();
    return FrameTimings{};
}

static bool FileExists(const std::string& path)
{
    FILE* fp = fopen(path.c_str(), "rb");
    if (!fp)
        return false;
    fclose(fp);
    return true;
}

static bool WriteBundledAsset(const std::string& path, const unsigned char* data, unsigned int size)
{
    FILE* fp = fopen(path.c_str(), "wb");
    if (!fp)
        return false;

    const bool written = fwrite(data, 1, size, fp) == size;
    fclose(fp);
    if (written && log_cb)
        log_cb(RETRO_LOG_INFO, "[Supermodel] Extracted bundled asset: %s\n", path.c_str());
    return written;
}

static std::string ResolveSystemAsset(const std::string& systemPath,
                                      const char* fileName,
                                      const unsigned char* bundledData = nullptr,
                                      unsigned int bundledSize = 0)
{
    const std::string preferredPath = systemPath + "/" + fileName;
    if (FileExists(preferredPath))
        return preferredPath;

    // Compatibility with the directory layout used by the initial port.
    const std::string legacyPath = systemPath + "/Config/" + fileName;
    if (FileExists(legacyPath))
        return legacyPath;

    if (bundledData && bundledSize && WriteBundledAsset(preferredPath, bundledData, bundledSize))
        return preferredPath;

    return preferredPath;
}

void LibretroWrapper::InitializePaths(const std::string& systemPath, const std::string& savePath)
{
    // The Supermodel subdirectory is owned by the frontend's system path.
    path_mkdir(systemPath.c_str());

    // External assets remain authoritative. The official embedded assets are
    // retained as a first-run fallback when neither the native nor legacy
    // system-directory layout provides a file.
    s_configFilePath   = ResolveSystemAsset(systemPath, "Supermodel.ini",
                                            bundled_supermodel_ini, bundled_supermodel_ini_len);
    s_gameXMLFilePath  = ResolveSystemAsset(systemPath, "Games.xml",
                                            bundled_games_xml, bundled_games_xml_len);
    s_musicXMLFilePath = ResolveSystemAsset(systemPath, "Music.xml");
    s_analysisPath     = systemPath + "/Analysis/";
    s_assetsPath       = systemPath + "/Assets/";
    s_savePath         = savePath + "/";

    if (log_cb)
    {
        log_cb(RETRO_LOG_INFO, "[Supermodel] Games.xml: %s\n", s_gameXMLFilePath.c_str());
        log_cb(RETRO_LOG_INFO, "[Supermodel] Supermodel.ini: %s\n", s_configFilePath.c_str());
    }
}

[[maybe_unused]] static void GLAPIENTRY DebugCallback(GLenum /*source*/, GLenum /*type*/, GLuint id,
                                                      GLenum /*severity*/, GLsizei /*length*/,
                                                      const GLchar* message, const void* /*userParam*/)
{
    printf("OGLDebug:: 0x%X: %s\n", id, message);
}

void LibretroWrapper::UpdateScreenSize(unsigned viewWidth, unsigned viewHeight,
                                       unsigned outputWidth, unsigned outputHeight)
{
    // If dimensions match and renderers are initialized, skip costly re-init
    if (viewWidth == xRes && viewHeight == yRes &&
        outputWidth == totalXRes && outputHeight == totalYRes &&
        superAA != nullptr)
        return;

    // As in standalone Supermodel: the 4:3 game area (xRes x yRes) is centred in the
    // output frame. In widescreen the frame is wider; New3D widens full-screen
    // viewports into the sides and Render2D keeps the 2D layers at 4:3 (or stretches
    // the background layer with WideBackground).
    xRes = std::min(viewWidth, outputWidth);
    yRes = std::min(viewHeight, outputHeight);
    totalXRes = outputWidth;
    totalYRes = outputHeight;
    xOffset = (totalXRes - xRes) / 2;
    yOffset = (totalYRes - yRes) / 2;

    if (Model3)
        Model3->PauseThreads();

    InitRenderers();

    if (Model3)
        Model3->ResumeThreads();
}

void LibretroWrapper::SaveFrameBuffer(const std::string& file)
{
    if (g_rhi)
    {
        ErrorLog("%s: the frontend has to take the screenshot.", g_rhi->label);
        return;
    }
    std::shared_ptr<uint8_t> pixels(new uint8_t[totalXRes * totalYRes * 4], std::default_delete<uint8_t[]>());
    glReadPixels(0, 0, totalXRes, totalYRes, GL_RGBA, GL_UNSIGNED_BYTE, pixels.get());
    bmp_write(file.c_str(), BMP_FORMAT_RGBA8, pixels.get(), totalXRes, totalYRes, true);
}

void LibretroWrapper::Screenshot()
{
    // The first number that is not taken
    char name[32];
    std::string file;
    unsigned number = 0;
    do
    {
        snprintf(name, sizeof(name), "Screenshot_%04u.bmp", number++);
        file = s_savePath + name;
    }
    while (path_is_valid(file.c_str()));

    InfoLog("Screenshot created: %s", file.c_str());
    this->SaveFrameBuffer(file);
}

/******************************************************************************
 Save States and NVRAM
******************************************************************************/

static const int STATE_FILE_VERSION = 6;  // keep in sync with standalone Supermodel
static unsigned s_saveSlot = 0;           // save state slot #

static void WriteState(IEmulator *Model3, blockfile_t *file)
{
  const int32_t fileVersion = STATE_FILE_VERSION;

  blockfile_new_block(file, "Supermodel Save State", "Supermodel Version " SUPERMODEL_VERSION);
  blockfile_write(file, &fileVersion, sizeof(fileVersion));
  blockfile_write_string(file, Model3->GetGame().name);
  Model3->SaveState(file);
}

static void SaveState(IEmulator *Model3, const std::string& savePath)
{
  const std::string file_path = savePath + Model3->GetGame().name + ".st" + std::to_string(s_saveSlot);
  blockfile_t file;
  void *data;
  size_t size;
  bool ok = false;

  blockfile_measure(&file);
  WriteState(Model3, &file);
  size = file.offset;
  data = malloc(size);
  if (data)
  {
    blockfile_open_write(&file, data, size);
    WriteState(Model3, &file);
    ok = blockfile_finish(&file) && filestream_write_file(file_path.c_str(), data, (int64_t)size);
    free(data);
  }
  if (ok)
    InfoLog("Saved state to '%s'.", file_path.c_str());
  else
    ErrorLog("Unable to save state to '%s'.", file_path.c_str());
}

static void LoadState(IEmulator *Model3, const std::string& savePath, std::string file_path = std::string())
{
  blockfile_t file;
  void *data = NULL;
  int64_t size = 0;
  int32_t fileVersion = 0;

  if (file_path.empty())
    file_path = savePath + Model3->GetGame().name + ".st" + std::to_string(s_saveSlot);

  if (!filestream_read_file(file_path.c_str(), &data, &size) || size <= 0)
  {
    ErrorLog("Unable to load state from '%s'.", file_path.c_str());
    free(data);
    return;
  }

  blockfile_open_read(&file, data, (size_t)size);
  if (!blockfile_find_block(&file, "Supermodel Save State"))
    ErrorLog("'%s' does not appear to be a valid save state file.", file_path.c_str());
  else if (!blockfile_read(&file, &fileVersion, sizeof(fileVersion)) || fileVersion != STATE_FILE_VERSION)
    ErrorLog("'%s' is incompatible with this version of Supermodel.", file_path.c_str());
  else
  {
    Model3->LoadState(&file);
    InfoLog("Loaded state from '%s'.", file_path.c_str());
  }
  free(data);
}

/******************************************************************************
 Video Callbacks
******************************************************************************/

static inputs_t *videoInputs = NULL;
static uint32_t currentInputs = 0;

bool BeginFrameVideo()
{
  return true;
}

void EndFrameVideo()
{
  // Show crosshairs for light gun games
  if (videoInputs && s_crosshair)
  {
    // Render2D/New3D restore framebuffer 0 after drawing. In the standalone
    // build that is the window backbuffer, in Libretro the frame is in the
    // frontend's framebuffer.
    if (!g_rhi)
      glBindFramebuffer(GL_FRAMEBUFFER, g_ctx->m_frameTarget);
    s_crosshair->Update(currentInputs, videoInputs, g_ctx->getXOffset(), g_ctx->getYOffset(), g_ctx->getXRes(), g_ctx->getYRes(), g_ctx->getTotalYRes());
  }
}

/******************************************************************************
 Frame Timing & Init
******************************************************************************/
// The frontend is about to destroy the GL context (context_destroy). Delete every GL
// object now, while that context is still current: the renderers and SuperAA. Deleting them later, from context_reset, would run on the new context,
// where the old names already belong to the frontend's own objects: on a Raspberry Pi
// with an input overlay, the overlay's texture was deleted and its name then became
// the core's render target, so the overlay showed the game frame upside down.
void LibretroWrapper::DestroyGLScreen()
{
    if (Render3D == nullptr && Render2D == nullptr && superAA == nullptr)
        return;

    const bool pauseThreads = Model3 && !paused;
    if (pauseThreads)
        Model3->PauseThreads();

    if (Render2D) render2d_free(Render2D);
    Render2D = nullptr;
    if (Render3D) Render3D->free(Render3D->real3d.object);
    Render3D = nullptr;
    if (superAA) super_aa_free(superAA);
    superAA  = nullptr;
    if (s_crosshair) s_crosshair->Free();
    // Nothing renders until context_reset re-creates the renderers (retro_run
    // skips the engine while the context is not ready); the game's textures must
    // be uploaded into the new ones.
    m_glObjectsReleased = Model3 != nullptr;

    if (pauseThreads)
        Model3->ResumeThreads();
}

bool LibretroWrapper::InitRenderers()
{
    // Runtime re-creation (widescreen, resolution, or after a GL context reset
    // released the previous renderers) vs the first creation.
    const bool recreated = Render3D != nullptr || m_glObjectsReleased;
    m_glObjectsReleased = false;
    if (Render2D) render2d_free(Render2D);
    Render2D = nullptr;
    if (Render3D) Render3D->free(Render3D->real3d.object);
    Render3D = nullptr;
    if (superAA) super_aa_free(superAA);
    superAA  = nullptr;
    if (s_crosshair) s_crosshair->Free();

    if (g_rhi)
    {
        const int scale = std::max(1, aaValue);
        rhi_config_t config;

        config.main_size     = RHI_PACK(totalXRes * scale, totalYRes * scale);
        config.output_size   = RHI_PACK(totalXRes, totalYRes);
        config.supersampling = scale;
        config.tile_filter   = static_cast<int>(xRes * scale == 496 && yRes * scale == 384 ? UpscaleMode::Nearest : upscaleMode);
        config.resolve       = scale > 1 || CRTcolors != CRTcolor::None;
        config.quads         = config_get_bool(&s_runtime_config, "QuadRendering", false) && (g_rhi->caps() & RHI_CAP_QUADS);
        if (config_get_bool(&s_runtime_config, "QuadRendering", false) && !config.quads)
            InfoLog("%s: no quad rendering here, quads are drawn as triangles.", g_rhi->label);
        if (!g_rhi->configure(&config))
        {
            ErrorLog("%s: unable to set up %ux%u.", g_rhi->label, totalXRes * scale, totalYRes * scale);
            return false;
        }
    }

    superAA = &m_superAA;
    super_aa_init(superAA, aaValue, static_cast<int>(CRTcolors), g_rhi);
    super_aa_resize(superAA, totalXRes, totalYRes);

    // SuperAA's source framebuffer, or 0 when no such pass is needed: the renderers
    // then draw straight into the frontend's framebuffer, see SetFrameTarget().
    const GLuint renderTarget = super_aa_target(superAA);

    Render2D = &m_render2D;
    render2d_init(Render2D, g_rhi);
    // Builds that include both renderers (HAVE_LEGACY3D, from the Makefile) select
    // one at runtime through the 3D Renderer option. Where Legacy3D is not built in,
    // New3D is the only choice; RENDERER=legacy builds are fixed to Legacy3D.
#if defined(USE_LEGACY3D)
    const bool legacy = !g_rhi;
#elif defined(HAVE_LEGACY3D)
    const bool legacy = !g_rhi && !config_get_bool(&s_runtime_config, "New3DEngine", false);
#endif
#if defined(HAVE_LEGACY3D) || defined(USE_LEGACY3D)
    if (legacy)
    {
        legacy3d_config_t config;

        config.vertex_shader          = config_get(&s_runtime_config, "VertexShader", "");
        config.fragment_shader        = config_get(&s_runtime_config, "FragmentShader", "");
        config.max_texture_maps       = config_get_int(&s_runtime_config, "MaxTexMaps", LEGACY3D_MAX_TEXTURE_MAPS);
        config.max_texture_map_extent = config_get_int(&s_runtime_config, "MaxTexMapExtent", 4);
        config.multi_texture          = config_get_bool(&s_runtime_config, "MultiTexture", false);
        config.wide_screen            = config_get_bool(&s_runtime_config, "WideScreen", false);
        config.no_white_flash         = config_get_bool(&s_runtime_config, "NoWhiteFlash", false);
#ifdef DEBUG
        config.highlight_poly_word    = config_get_int(&s_runtime_config, "Debug/HighlightPolyHeaderIdx", -1);
        config.highlight_poly_mask    = config_get_unsigned(&s_runtime_config, "Debug/HighlightPolyHeaderMask", 0);
        config.highlight_node_word    = config_get_int(&s_runtime_config, "Debug/HighlightCullingNodeIdx", -1);
        config.highlight_node_mask    = config_get_unsigned(&s_runtime_config, "Debug/HighlightCullingNodeMask", 0);
        config.flush_models           = config_get_bool(&s_runtime_config, "Debug/ForceFlushModels", false);
#endif
        if (!legacy3d_create(&m_render3D, &config))
        {
            ErrorLog("No memory for the 3D renderer.");
            return false;
        }
    }
    else
#endif
    {
        new3d_config_t config;

        config.rhi            = g_rhi;
        config.quads          = config_get_bool(&s_runtime_config, "QuadRendering", false);
        config.wide_screen    = config_get_bool(&s_runtime_config, "WideScreen", false);
        config.no_white_flash = config_get_bool(&s_runtime_config, "NoWhiteFlash", false);
        if (!new3d_create(&m_render3D, &config))
        {
            ErrorLog("No memory for the 3D renderer.");
            return false;
        }
    }
    Render3D = &m_render3D;

    unsigned render_xRes = xRes;
    unsigned render_xOffset = xOffset;

    render2d_configure(Render2D,
            render_xOffset*aaValue, yOffset*aaValue,
            render_xRes*aaValue, yRes*aaValue,
            totalXRes*aaValue, totalYRes*aaValue,
            renderTarget, static_cast<int>(upscaleMode));

    if (!Render3D->configure(Render3D->real3d.object,
            render_xOffset*aaValue, yOffset*aaValue,
            render_xRes*aaValue, yRes*aaValue,
            totalXRes*aaValue, totalYRes*aaValue,
            renderTarget))
        return false;

    // Initialize crosshair if it exists and hasn't been initialized yet
    if (s_crosshair)
    {
        if (s_crosshair->Init() != Result::OKAY)
        {
            InfoLog("[Supermodel] Crosshair initialization failed (Assets missing?), falling back to vector mode.");
        }
    }

    Model3->AttachRenderers(Render2D, &Render3D->real3d, superAA);

    // A renderer created while a game is running starts with an empty texture sheet
    // although the emulated texture RAM still holds the game's textures, so every model
    // already in memory renders black until the game writes its textures again. Re-upload
    // the whole sheet, as CReal3D::LoadState does after a state load.
    if (recreated)
        Render3D->real3d.upload_textures(Render3D->real3d.object, 0, 0, 0, 2048, 2048);
    return true;
}

int LibretroWrapper::SuperModelInit(const game_t &game) {

  initialState = config_get(&s_runtime_config, "InitStateFile", "");

  gameHasLightguns = false;
  quit = false;
  paused = false;

  // Initialize and load ROMs
  if (Result::OKAY != Model3->Init())
    return 1;
  if (Model3->LoadGame(game, rom_set) != Result::OKAY)
    return 1;
  rom_set_close(rom_set);
  rom_set = nullptr;

  load_custom_music(s_musicXMLFilePath.c_str(), &game);

  totalXRes = xRes = config_get_unsigned(&s_runtime_config, "XResolution", 0);
  totalYRes = yRes = config_get_unsigned(&s_runtime_config, "YResolution", 0);
  // A new content load starts with no margins from the previous wide viewport.
  xOffset = yOffset = 0;


  gameHasLightguns = !!(game.inputs &
    (GAME_INPUT_GUN1 | GAME_INPUT_GUN2 |
     GAME_INPUT_ANALOG_GUN1 | GAME_INPUT_ANALOG_GUN2));
  currentInputs = game.inputs;
  
  if (gameHasLightguns)
    videoInputs = Inputs;
  else
    videoInputs = nullptr;

  retro_rumble_interface rumble;
  if (environ_cb && environ_cb(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE, &rumble))
    m_inputs.devices.set_rumble = rumble.set_rumble_state;

  m_outputs = outputs_t{};
  Model3->AttachInputs(Inputs);
  Model3->AttachOutputs(&m_outputs);
  CModel3* m3 = dynamic_cast<CModel3*>(Model3);
  if (m3 && log_cb)
    log_cb(RETRO_LOG_INFO, "[Supermodel] DriveBoard ptr=%p IsAttached=%d\n", 
           (void*)m3->GetDriveBoard(), drive_board_attached(m3->GetDriveBoard()) ? 1 : 0);
  
  Model3->Reset();

  if (!initialState.empty())
    LoadState(Model3, s_savePath, initialState);

  fpsFramesElapsed = 0;
  return 0;
}

// The performance counter is only read while the timing overlay is on
static uint64_t TimingNow()
{
    return g_options.timing_overlay ? (uint64_t)cpu_features_get_perf_counter() : 0;
}

int LibretroWrapper::Supermodel(const game_t &game, bool skipRender)
{
    (void)game;
    const auto engineStart = TimingNow();
    // One video frame carries exactly 44.1 kHz worth of audio for the selected
    // Model 3 Timing Mode: 735 frames of it at 60 Hz, 766 or 767 in turn at the
    // native 57.524 Hz. The sound board runs for as long and writes them where
    // the frontend takes them from.
    const unsigned audioFrames = (std::min)((unsigned)AUDIO_MAX_FRAMES,
        LibretroTiming::NextAudioFrames(m_frameRateMicroHz, m_audioFrameRemainder));
    if (paused)
    {
        Model3->RenderFrame();
        memset(audio_frames, 0, audioFrames * 2 * sizeof(INT16));
    }
    else
        Model3->RunFrame(skipRender, audio_frames, audioFrames);

    const auto audioStart = TimingNow();
    lastEngineTicks = audioStart - engineStart;
    PlayAudio(audioFrames);
    lastAudioSubmitTicks = TimingNow() - audioStart;

    if (INPUT_PRESSED(Inputs->ui_exit))
    {
      quit = true;
    }
    else if (INPUT_PRESSED(Inputs->ui_reset))
    {
      Reset();
    }
    else if (INPUT_PRESSED(Inputs->ui_pause))
    {
      paused = !paused;
      if (paused) Model3->PauseThreads();
      else        Model3->ResumeThreads();

      m_outputs.values[OUTPUT_PAUSE] = paused;
    }
    else if (INPUT_PRESSED(Inputs->ui_save_state))
    {
      if (!paused) Model3->PauseThreads();
      SaveState(Model3, s_savePath);
      if (!paused) Model3->ResumeThreads();
    }
    else if (INPUT_PRESSED(Inputs->ui_change_slot))
    {
      ++s_saveSlot;
      s_saveSlot %= 10;
      printf("Save slot: %d\n", s_saveSlot);
    }
    else if (INPUT_PRESSED(Inputs->ui_load_state))
    {
      if (!paused) Model3->PauseThreads();
      LoadState(Model3, s_savePath);
      if (!paused) Model3->ResumeThreads();
    }
    else if (INPUT_PRESSED(Inputs->ui_music_vol_up))
    {
      if (*Model3->GetGame().mpeg_board) {
        int vol = (std::min)(200, config_get_int(&s_runtime_config, "MusicVolume", 0) + 10);
        config_set_int(&s_runtime_config, "MusicVolume", vol);
      }
    }
    else if (INPUT_PRESSED(Inputs->ui_music_vol_down))
    {
      if (*Model3->GetGame().mpeg_board) {
        int vol = (std::max)(0, config_get_int(&s_runtime_config, "MusicVolume", 0) - 10);
        config_set_int(&s_runtime_config, "MusicVolume", vol);
      }
    }
    else if (INPUT_PRESSED(Inputs->ui_sound_vol_up))
    {
      int vol = (std::min)(200, config_get_int(&s_runtime_config, "SoundVolume", 0) + 10);
      config_set_int(&s_runtime_config, "SoundVolume", vol);
    }
    else if (INPUT_PRESSED(Inputs->ui_sound_vol_down))
    {
      int vol = (std::max)(0, config_get_int(&s_runtime_config, "SoundVolume", 0) - 10);
      config_set_int(&s_runtime_config, "SoundVolume", vol);
    }
    else if (INPUT_PRESSED(Inputs->ui_select_crosshairs) && gameHasLightguns)
    {
      int crosshairs = (config_get_unsigned(&s_runtime_config, "Crosshairs", 0) + 1) & 3;
      config_set_int(&s_runtime_config, "Crosshairs", crosshairs);
    }
    else if (INPUT_PRESSED(Inputs->ui_clear_nvram))
    {
      Model3->ClearNVRAM();
      puts("NVRAM cleared.");
    }
    else if (INPUT_PRESSED(Inputs->ui_screenshot))
    {
      Screenshot();
    }

   if (config_get_bool(&s_runtime_config, "ShowFrameRate", false))
    {
      fpsFramesElapsed += 1;
    }

  return 0;
}

void LibretroWrapper::ShutDownSupermodel()
{
  if (Model3)
    Model3->PauseThreads();

  // Stop rumble after the drive-board thread has paused, while the Libretro
  // input interface is still alive. Otherwise the thread can overwrite an
  // earlier stop command during teardown.
  if (Inputs)
    input_devices_stop_effects(&Inputs->devices);

  // NOTE: NVRAM is now saved by retro_unload_game() to the libretro buffer
  // Don't call SaveNVRAM() here - it would save to a file, which we don't want

  CloseAudio();

  delete Model3;
  Model3 = nullptr;

  if (Inputs)
    inputs_free(Inputs);
  Inputs = nullptr;

  videoInputs = nullptr;
  currentInputs = 0;

  if (Render2D)
    render2d_free(Render2D);
  Render2D = nullptr;
  if (Render3D)
    Render3D->free(Render3D->real3d.object);
  Render3D = nullptr;
  if (superAA)
    super_aa_free(superAA);
  superAA = nullptr;
  if (s_crosshair)
    s_crosshair->Free();

  delete s_crosshair;
  s_crosshair = nullptr;

  game = game_t{};
  rom_set_close(rom_set);
  rom_set = nullptr;
}

/******************************************************************************
 Entry Point and Command Line Processing
******************************************************************************/

// Same sequence as the uiReset hotkey handler: the render/sound threads must be parked
// while the machine is reset, or they keep touching state that Reset() is tearing down.
void LibretroWrapper::PauseMachine()
{
  if (Model3 && !paused)
    Model3->PauseThreads();
}

void LibretroWrapper::ResumeMachine()
{
  if (Model3 && !paused)
    Model3->ResumeThreads();
}

void LibretroWrapper::Reset()
{
    if (!Model3)
        return;
    if (!paused) Model3->PauseThreads();
    // Drive board effects do not survive the reset; neither should the motors.
    if (Inputs)
        input_devices_stop_effects(&Inputs->devices);
    Model3->Reset();
    m_audioFrameRemainder = 0;
    if (!paused) Model3->ResumeThreads();
    InfoLog("Model 3 reset.");
}

int LibretroWrapper::Emulate(const char* romPath)
{
    SetLogSink(LogToFrontend);

    InfoLog("Supermodel Version " SUPERMODEL_VERSION);

    if (Model3 || Inputs)
    {
        ErrorLog("A Supermodel session is already active.");
        return 1;
    }

    // Games.xml is the one of the system directory, or the bundled one without it
    char *xml = nullptr;
    int64_t xmlSize = 0;
    if (filestream_read_file(s_gameXMLFilePath.c_str(), reinterpret_cast<void**>(&xml), &xmlSize) && xmlSize > 0)
        InfoLog("Loaded Games.xml (%s)", s_gameXMLFilePath.c_str());
    else
    {
        free(xml);
        InfoLog("Using bundled Games.xml");
        xmlSize = bundled_games_xml_len;
        xml     = static_cast<char*>(malloc(bundled_games_xml_len + 1));
        if (!xml)
            return 1;
        memcpy(xml, bundled_games_xml, bundled_games_xml_len);
        xml[xmlSize] = '\0';
    }
    rom_set = rom_set_open(&game, xml, static_cast<size_t>(xmlSize), s_gameXMLFilePath.c_str(), romPath);
    if (!rom_set)
        return 1;

    // The settings: the defaults, then those of Supermodel.ini for all games and
    // for this one. The file is optional: InitializePaths() extracts the bundled
    // copy on first run, and the core never writes it afterwards.
    {
        void *ini = nullptr;
        int64_t iniSize = 0;
        config_free(&s_runtime_config);
        config_set_defaults(&s_runtime_config);
        if (filestream_exists(s_configFilePath.c_str()) &&
            filestream_read_file(s_configFilePath.c_str(), &ini, &iniSize))
        {
            InfoLog("Using configuration file: %s", s_configFilePath.c_str());
            config_set_ini(&s_runtime_config, static_cast<char*>(ini), "Global", s_configFilePath.c_str());
            config_set_ini(&s_runtime_config, static_cast<char*>(ini), game.name, nullptr);
        }
        free(ini);

        // After the file, so an explicit core option beats the on-disk Supermodel.ini
        config_apply_layouts(&s_runtime_config, game.inputs);
        config_set_int(&s_runtime_config, "UpscaleMode", g_options.upscale_mode);
        config_set_bool(&s_runtime_config, "New3DEngine", g_options.renderer_3d == RENDERER_3D_NEW3D);
        config_set_bool(&s_runtime_config, "MultiTexture", g_options.renderer_3d == RENDERER_3D_LEGACY3D && g_options.legacy_multi_texture);
        config_set_bool(&s_runtime_config, "QuadRendering", g_options.renderer_3d == RENDERER_3D_NEW3D && g_options.quad_rendering);
        config_set_int(&s_runtime_config, "Supersampling", g_options.supersampling);
        config_set_bool(&s_runtime_config, "NoWhiteFlash", g_options.no_white_flash);
        // Sound emulation is fixed for the session: Model3 reads EmulateSound
        // when content starts (Sound Enable is restart-dependent).
        config_set_bool(&s_runtime_config, "EmulateSound", g_options.sound_enable);
        // The drive board only generates force effects when Supermodel's
        // ForceFeedback is set; it reads this when the board is reset.
        config_set_bool(&s_runtime_config, "ForceFeedback", g_options.force_feedback);
        // The network board is simulated, over the frontend's netpacket transport.
        config_set_bool(&s_runtime_config, "Network", g_options.network_board);
        config_set_int(&s_runtime_config, "NetworkCabinets", g_options.network_cabinets);
        config_set_int(&s_runtime_config, "CRTcolors", g_options.renderer_3d == RENDERER_3D_NEW3D ? g_options.crt_colors : 0);
        config_set_bool(&s_runtime_config, "LegacySoundDSP", g_options.legacy_sound_dsp);
        config_set_bool(&s_runtime_config, "MultiThreaded", g_options.emulation_threading != EMULATION_SINGLE_THREAD);
        config_set_bool(&s_runtime_config, "GPUMultiThreaded", g_options.emulation_threading == EMULATION_MULTI_THREADED_GPU);
        InfoLog("Libretro emulation threading: MultiThreaded=%d, GPUMultiThreaded=%d",
                config_get_bool(&s_runtime_config, "MultiThreaded", false),
                config_get_bool(&s_runtime_config, "GPUMultiThreaded", false));

        const bool nativeTiming = g_options.av_timing_mode == AV_TIMING_NATIVE;
        m_frameRateMicroHz = LibretroTiming::FrameRateMicroHz(nativeTiming);
        m_audioFrameRemainder = 0;
        // Supermodel's RefreshRate and SoundFreq follow the timing mode
        const float framesPerSecond = static_cast<float>(GetFramesPerSecond());
        config_set_float(&s_runtime_config, "RefreshRate", framesPerSecond);
        config_set_float(&s_runtime_config, "SoundFreq", framesPerSecond);
        InfoLog("Libretro timing: %.6f Hz video, %u Hz audio", GetFramesPerSecond(),
                LibretroTiming::kAudioSampleRate);
    }

    aaValue   = config_get_int(&s_runtime_config, "Supersampling", 0);
    CRTcolors = (CRTcolor)config_get_int(&s_runtime_config, "CRTcolors", 0);   // 0 = None; was never read, left indeterminate
    upscaleMode = static_cast<UpscaleMode>(config_get_int(&s_runtime_config, "UpscaleMode", 0));

    inputs_init(&m_inputs);
    Inputs = &m_inputs;

    // Allocate crosshair object (Initialization deferred to InitRenderers)
    if (s_crosshair) delete s_crosshair;
    s_crosshair = new CCrosshair(s_runtime_config);

    auto model3 = std::make_unique<CModel3>(s_runtime_config);
    inputs_load(Inputs, &s_runtime_config);

    // Fire up Supermodel
    Model3 = model3.release();
    return 0;
}

bool LibretroWrapper::InitGL()
{
    if (g_rhi)
        return InitRenderers();

    static bool glsym_done = false;
    if (!glsym_done)
    {
#if !defined(ANDROID) && !defined(CORE_GLES)
        rglgen_resolve_symbols(hw_render.get_proc_address);
#endif
        glsym_done = true;
    }

    // CRITICAL: Ensure internal textures (fonts, UI) are 1-byte aligned 
    // to match the fix in libretro.cpp. This prevents artifacts on legacy GL drivers.
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);

    glDisable(GL_DITHER);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);

    return InitRenderers();
}

void LibretroWrapper::SetFrameTarget(GLuint fbo)
{
    m_frameTarget = fbo;
    if (g_rhi)
        return;

    // With supersampling or CRT colour active the renderers draw into SuperAA's
    // high-resolution source, and its resolve pass writes the finished frame.
    if (super_aa_target(superAA) != 0)
        super_aa_set_output_target(superAA, fbo);
    else
    {
        render2d_set_render_target(Render2D, fbo);
        Render3D->set_render_target(Render3D->real3d.object, fbo);
    }
}

void LibretroWrapper::SetWidescreen(bool enabled, bool wideBackground)
{
    // WideBackground is read by Render2D every frame, so it applies live.
    config_set_bool(&s_runtime_config, "WideBackground", enabled && wideBackground);

    // Check if the value actually changed
    bool current_value = config_get_bool(&s_runtime_config, "WideScreen", false);
    if (current_value == enabled) {
        // No change, skip reinitialization
        return;
    }

    config_set_bool(&s_runtime_config, "WideScreen", enabled);

    // Only reinit renderers if they already exist (i.e. GL context is live).
    // On initial load, InitRenderers() will be called later by context_reset()
    // and will pick up the correct WideScreen value from s_runtime_config.
    if (Render2D == nullptr) {
        return;
    }

    if (Model3) Model3->PauseThreads();
    InitRenderers();
    if (Model3) Model3->ResumeThreads();
}

void LibretroWrapper::SetServiceOnSticks(bool enabled)
{
    if (Inputs)
        Inputs->devices.service_on_sticks = enabled;
}

// Re-applies the Driving Controls Layout to a running game: rewrite the gear/pedal
// mappings in the runtime config, then have Supermodel re-parse its input mappings, as
// it does when content is loaded. RetroArch's Restart (retro_reset) only resets the
// board, so without this a layout change needed the content to be closed and reloaded.
void LibretroWrapper::ApplyDrivingLayout()
{
    config_apply_driving_layout(&s_runtime_config);
    if (!Inputs)
        return;

    const bool pauseThreads = Model3 && !paused;
    if (pauseThreads)
        Model3->PauseThreads();
    inputs_load(Inputs, &s_runtime_config);
    if (pauseThreads)
        Model3->ResumeThreads();
}

void LibretroWrapper::SetCrosshairs(unsigned mask)
{
    mask &= 3u;
    config_set_int(&s_runtime_config, "Crosshairs", static_cast<int>(mask));
}

void LibretroWrapper::SetNetworkBoard(bool connected)
{
    config_set_bool(&s_runtime_config, "Network", connected);
}

void LibretroWrapper::SetNetworkCabinets(unsigned cabinets)
{
    cabinets = std::max(1u, std::min(17u, cabinets));
    config_set_int(&s_runtime_config, "NetworkCabinets", cabinets);
}

void LibretroWrapper::SetSoundVolume(int volume)
{
    config_set_int(&s_runtime_config, "SoundVolume", volume);
}

void LibretroWrapper::SetMusicVolume(int volume)
{
    config_set_int(&s_runtime_config, "MusicVolume", volume);
}
