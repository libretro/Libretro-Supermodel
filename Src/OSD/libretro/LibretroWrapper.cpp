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
#include "Util/Format.h"
#include "Util/NewConfig.h"
#include "Util/ConfigBuilders.h"
#include "GameLoader.h"
#include "libretro_cbs.h"
#include "vfs_ioapi.h"
#include "Graphics/Legacy3D/Legacy3D.h"
#include "Graphics/New3D/New3D.h"
#include "Graphics/RHI/rhi.h"
#include "Model3/IEmulator.h"
#include "Model3/Model3.h"
#include "OSD/Audio.h"
#include "Graphics/Render2D.h"
#include "Sound/MPEG/MpegAudio.h"
#include "Util/BMPFile.h"
#include "libretroCrosshair.h"
#include "LibretroWrapper.h"
#include "CLibretroInputSystem.h"
#include "CLibretroOutputSystem.h"
#include "libretroGui.h"
#include "LibretroConfigProvider.h"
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

/*
 * Custom music: tracks that play in place of the MPEG ROM's.
 *
 * <games>
 *  <game name="...">
 *    <track mpeg_rom_start_offset="" file_start_offset="0" filepath="song1.mp3" />
 *    <track mpeg_rom_start_offset="" file_start_offset="0x1000" filepath="song2.mp3" />
 *  </game>
 * </games>
 */
static void LoadCustomTracks(const std::string &music_filepath, const Game &game)
{
  mpeg_audio_clear_custom_tracks();

  // No MPEG board, or no configuration file, which is optional
  if (game.mpeg_board.empty() || !filestream_exists(music_filepath.c_str()))
    return;

  Util::Config::Node xml("xml");
  if (Util::Config::FromXMLFile(&xml, music_filepath))
  {
    ErrorLog("Custom music configuration file could not be loaded. Original game tracks will be used.");
    return;
  }

  for (auto it = xml.begin(); it != xml.end(); ++it)
  {
    auto &root_node = *it;
    if (root_node.Key() != "games")
      continue;

    for (auto &game_node: root_node)
    {
      if (game_node.Key() != "game" || game_node["name"].Empty() ||
          game_node["name"].ValueAs<std::string>() != game.name)
        continue;

      for (auto &track_node: game_node)
      {
        if (track_node.Key() != "track")
          continue;

        size_t file_start_offset = 0;
        if (track_node["mpeg_rom_start_offset"].Empty())
        {
          ErrorLog("%s: Track in '%s' is missing 'mpeg_rom_start_offset' attribute and will be ignored.", music_filepath.c_str(), game.name.c_str());
          continue;
        }
        if (track_node["filepath"].Empty())
        {
          ErrorLog("%s: Track in '%s' is missing 'filepath' attribute and will be ignored.", music_filepath.c_str(), game.name.c_str());
          continue;
        }
        if (track_node["file_start_offset"].Exists())
          file_start_offset = track_node["file_start_offset"].ValueAs<size_t>();
        const std::string filepath = track_node["filepath"].ValueAs<std::string>();
        const uint32_t mpeg_rom_start_offset = track_node["mpeg_rom_start_offset"].ValueAs<uint32_t>();

        switch (mpeg_audio_add_custom_track(mpeg_rom_start_offset, filepath.c_str(), file_start_offset))
        {
        case MPEG_AUDIO_TRACK_ADDED:
          InfoLog("Loaded custom track: %s.", filepath.c_str());
          break;
        case MPEG_AUDIO_TRACK_DUPLICATE:
          ErrorLog("%s: Multiple tracks defined for '%s' MPEG ROM offset 0x%08x. Only the first will be used.", music_filepath.c_str(), game.name.c_str(), mpeg_rom_start_offset);
          break;
        case MPEG_AUDIO_TRACK_UNREADABLE:
          ErrorLog("Unable to load music track from disk: %s.", filepath.c_str());
          break;
        }
      }
    }
  }
}

static Util::Config::Node s_runtime_config("Global");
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
    // Use the negotiated Libretro VFS instead of relying on filesystem helper
    // symbols that are not part of the frontend ABI.
    if (g_vfs_interface && g_vfs_interface->mkdir)
    {
        // VFS mkdir is single-level: create the parent first, then the target.
        const size_t lastSlash = systemPath.rfind('/');
        if (lastSlash != std::string::npos)
            g_vfs_interface->mkdir(systemPath.substr(0, lastSlash).c_str());
        g_vfs_interface->mkdir(systemPath.c_str());
    }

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
    Util::WriteSurfaceToBMP<Util::RGBA8>(file, pixels.get(), totalXRes, totalYRes, true);
}

void LibretroWrapper::Screenshot()
{
    // The first number that is not taken
    std::string file;
    unsigned number = 0;
    do
    {
        file = Util::Format() << s_savePath
            << "Screenshot_" << std::setfill('0') << std::setw(4) << number++ << ".bmp";
    }
    while (path_is_valid(file.c_str()));

    std::cout << "Screenshot created: " << file << std::endl;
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
  blockfile_write_string(file, Model3->GetGame().name.c_str());
  Model3->SaveState(file);
}

static void SaveState(IEmulator *Model3, const std::string& savePath)
{
  const std::string file_path = Util::Format() << savePath << Model3->GetGame().name << ".st" << s_saveSlot;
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
    file_path = Util::Format() << savePath << Model3->GetGame().name << ".st" << s_saveSlot;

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

static CInputs *videoInputs = NULL;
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
        config.quads         = s_runtime_config["QuadRendering"].ValueAs<bool>() && (g_rhi->caps() & RHI_CAP_QUADS);
        if (s_runtime_config["QuadRendering"].ValueAs<bool>() && !config.quads)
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
    const bool legacy = !g_rhi && !s_runtime_config["New3DEngine"].ValueAs<bool>();
#endif
#if defined(HAVE_LEGACY3D) || defined(USE_LEGACY3D)
    if (legacy)
    {
        const std::string vertexShader   = s_runtime_config["VertexShader"].ValueAs<std::string>();
        const std::string fragmentShader = s_runtime_config["FragmentShader"].ValueAs<std::string>();
        legacy3d_config_t config;

        config.vertex_shader          = vertexShader.c_str();
        config.fragment_shader        = fragmentShader.c_str();
        config.max_texture_maps       = s_runtime_config["MaxTexMaps"].ValueAsDefault<int>(LEGACY3D_MAX_TEXTURE_MAPS);
        config.max_texture_map_extent = s_runtime_config["MaxTexMapExtent"].ValueAsDefault<int>(4);
        config.multi_texture          = s_runtime_config["MultiTexture"].ValueAs<bool>();
        config.wide_screen            = s_runtime_config["WideScreen"].ValueAs<bool>();
        config.no_white_flash         = s_runtime_config["NoWhiteFlash"].ValueAs<bool>();
#ifdef DEBUG
        config.highlight_poly_word    = s_runtime_config["Debug/HighlightPolyHeaderIdx"].ValueAsDefault<int>(-1);
        config.highlight_poly_mask    = s_runtime_config["Debug/HighlightPolyHeaderMask"].ValueAsDefault<uint32_t>(0);
        config.highlight_node_word    = s_runtime_config["Debug/HighlightCullingNodeIdx"].ValueAsDefault<int>(-1);
        config.highlight_node_mask    = s_runtime_config["Debug/HighlightCullingNodeMask"].ValueAsDefault<uint32_t>(0);
        config.flush_models           = s_runtime_config["Debug/ForceFlushModels"].ValueAsDefault<bool>(false);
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
        config.quads          = s_runtime_config["QuadRendering"].ValueAs<bool>();
        config.wide_screen    = s_runtime_config["WideScreen"].ValueAs<bool>();
        config.no_white_flash = s_runtime_config["NoWhiteFlash"].ValueAs<bool>();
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

int LibretroWrapper::SuperModelInit(const Game &game) {

  initialState = s_runtime_config["InitStateFile"].ValueAs<std::string>();

  gameHasLightguns = false;
  quit = false;
  paused = false;

  // Initialize and load ROMs
  if (Result::OKAY != Model3->Init())
    return 1;
  if (Model3->LoadGame(game, rom_set) != Result::OKAY)
    return 1;
  rom_set = ROMSet();  

  LoadCustomTracks(s_musicXMLFilePath, game);

  totalXRes = xRes = s_runtime_config["XResolution"].ValueAs<unsigned>();
  totalYRes = yRes = s_runtime_config["YResolution"].ValueAs<unsigned>();
  // A new content load starts with no margins from the previous wide viewport.
  xOffset = yOffset = 0;
  snprintf(baseTitleStr, sizeof(baseTitleStr), "Supermodel - %s", game.title.c_str());


  gameHasLightguns = !!(game.inputs &
    (Game::INPUT_GUN1 | Game::INPUT_GUN2 |
     Game::INPUT_ANALOG_GUN1 | Game::INPUT_ANALOG_GUN2));
  currentInputs = game.inputs;
  
  if (gameHasLightguns)
    videoInputs = Inputs;
  else
    videoInputs = nullptr;

  // --- FORCE FEEDBACK & OUTPUTS INITIALIZATION ---
  
  // 1. Initialize the concrete Output system if it hasn't been already
  if (Outputs == nullptr) {
      Outputs = new CLibretroOutputSystem();
  }

  // 2. Fetch the Rumble Interface from the Libretro environment
  // (Assuming you have access to the environment callback here)
  retro_rumble_interface rumble;
  if (environ_cb && environ_cb(RETRO_ENVIRONMENT_GET_RUMBLE_INTERFACE, &rumble)) {
      // We must cast the IInputSystem pointer to our specific Libretro implementation
      // to access the rumble setter.
      auto* libInput = static_cast<CLibretroInputSystem*>(m_inputSystem.get());
      if (libInput) {
          libInput->SetRumbleInterface(rumble);
          printf("[Supermodel] Libretro Rumble Interface initialized.\n");
      }
  }

  // 3. Attach everything to the Model 3 Core
  Model3->AttachInputs(Inputs);
  Model3->AttachOutputs(Outputs);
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

int LibretroWrapper::Supermodel(const Game &game, bool skipRender)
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

    if (Inputs->uiExit->Pressed())
    {
      quit = true;
    }
    else if (Inputs->uiReset->Pressed())
    {
      Reset();
    }
    else if (Inputs->uiPause->Pressed())
    {
      paused = !paused;
      if (paused) Model3->PauseThreads();
      else        Model3->ResumeThreads();

      if (Outputs != NULL)
        Outputs->SetValue(OutputPause, paused);
    }
    else if (Inputs->uiSaveState->Pressed())
    {
      if (!paused) Model3->PauseThreads();
      SaveState(Model3, s_savePath);
      if (!paused) Model3->ResumeThreads();
    }
    else if (Inputs->uiChangeSlot->Pressed())
    {
      ++s_saveSlot;
      s_saveSlot %= 10;
      printf("Save slot: %d\n", s_saveSlot);
    }
    else if (Inputs->uiLoadState->Pressed())
    {
      if (!paused) Model3->PauseThreads();
      LoadState(Model3, s_savePath);
      if (!paused) Model3->ResumeThreads();
    }
    else if (Inputs->uiMusicVolUp->Pressed())
    {
      if (!Model3->GetGame().mpeg_board.empty()) {
        int vol = (std::min)(200, s_runtime_config["MusicVolume"].ValueAs<int>() + 10);
        s_runtime_config.Get("MusicVolume").SetValue(vol);
      }
    }
    else if (Inputs->uiMusicVolDown->Pressed())
    {
      if (!Model3->GetGame().mpeg_board.empty()) {
        int vol = (std::max)(0, s_runtime_config["MusicVolume"].ValueAs<int>() - 10);
        s_runtime_config.Get("MusicVolume").SetValue(vol);
      }
    }
    else if (Inputs->uiSoundVolUp->Pressed())
    {
      int vol = (std::min)(200, s_runtime_config["SoundVolume"].ValueAs<int>() + 10);
      s_runtime_config.Get("SoundVolume").SetValue(vol);
    }
    else if (Inputs->uiSoundVolDown->Pressed())
    {
      int vol = (std::max)(0, s_runtime_config["SoundVolume"].ValueAs<int>() - 10);
      s_runtime_config.Get("SoundVolume").SetValue(vol);
    }
    else if (Inputs->uiSelectCrosshairs->Pressed() && gameHasLightguns)
    {
      int crosshairs = (s_runtime_config["Crosshairs"].ValueAs<unsigned>() + 1) & 3;
      s_runtime_config.Get("Crosshairs").SetValue(crosshairs);
    }
    else if (Inputs->uiClearNVRAM->Pressed())
    {
      Model3->ClearNVRAM();
      puts("NVRAM cleared.");
    }
    else if (Inputs->uiToggleFrLimit->Pressed())
    {
      s_runtime_config.Get("Throttle").SetValue(!s_runtime_config["Throttle"].ValueAs<bool>());
    }
    else if (Inputs->uiScreenshot->Pressed())
    {
      Screenshot();
    }

   if (s_runtime_config["ShowFrameRate"].ValueAs<bool>())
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
  auto libretroInput = std::static_pointer_cast<CLibretroInputSystem>(m_inputSystem);
  if (libretroInput)
    libretroInput->StopAllRumble();

  // NOTE: NVRAM is now saved by retro_unload_game() to the libretro buffer
  // Don't call SaveNVRAM() here - it would save to a file, which we don't want

  CloseAudio();

  delete Model3;
  Model3 = nullptr;

  delete Inputs;
  Inputs = nullptr;

  delete Outputs;
  Outputs = nullptr;

  m_inputSystem.reset();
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

  game = Game();
  rom_set = ROMSet();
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
    auto libretroInput = std::static_pointer_cast<CLibretroInputSystem>(m_inputSystem);
    if (libretroInput) libretroInput->StopAllRumble();
    Model3->Reset();
    m_audioFrameRemainder = 0;
    if (!paused) Model3->ResumeThreads();
    InfoLog("Model 3 reset.");
}

int LibretroWrapper::Emulate(const char* romPath)
{
    SetLogSink(LogToFrontend);

    InfoLog("Supermodel Version " SUPERMODEL_VERSION);
  
    // Load and Merge Configuration
    Util::Config::Node fileConfig("Global");
    {
        Util::Config::Node fileConfigWithDefaults("Global");
        // Supermodel.ini is optional: InitializePaths() extracts the bundled
        // copy on first run, and the core never writes it afterwards. Without
        // a readable file the built-in defaults apply.
        if (FileExists(s_configFilePath))
        {
            Util::Config::FromINIFile(&fileConfig, s_configFilePath);
            InfoLog("Using configuration file: %s", s_configFilePath.c_str());
        }
        Util::Config::MergeINISections(&fileConfigWithDefaults, LibretroConfigProvider::DefaultConfig(s_gameXMLFilePath), fileConfig); 

        fileConfigWithDefaults.Set("GameXMLFile", s_gameXMLFilePath);
        {
            std::string xml_file = fileConfigWithDefaults["GameXMLFile"].ValueAs<std::string>();

            // Set VFS backend for ROM ZIP loading (bypasses Android scoped storage)
            if (g_vfs_interface) {
                static zlib_filefunc64_def vfs_filefunc;
                fill_retro_vfs_filefunc64(&vfs_filefunc, g_vfs_interface);
                GameLoader::SetZipFilefunc(&vfs_filefunc);
            }

            // Load Games.xml via VFS when available (Android scoped storage safe),
            // falling back to the bundled bytes embedded in the binary.
            std::string xml_text;
            bool xml_loaded = false;
            if (g_vfs_interface) {
                auto *f = g_vfs_interface->open(xml_file.c_str(), RETRO_VFS_FILE_ACCESS_READ, RETRO_VFS_FILE_ACCESS_HINT_NONE);
                if (f) {
                    int64_t size = g_vfs_interface->size(f);
                    if (size > 0) {
                        xml_text.resize((size_t)size);
                        g_vfs_interface->read(f, xml_text.data(), (uint64_t)size);
                        xml_loaded = true;
                        log_cb(RETRO_LOG_INFO, "[Supermodel] Loaded Games.xml via VFS (%s)\n", xml_file.c_str());
                    }
                    g_vfs_interface->close(f);
                }
            }
            if (!xml_loaded) {
                log_cb(RETRO_LOG_INFO, "[Supermodel] Using bundled Games.xml\n");
                xml_text.assign(reinterpret_cast<const char *>(bundled_games_xml), bundled_games_xml_len);
            }

            GameLoader loader(xml_text.data(), xml_text.size(), xml_file);
            if (loader.Load(&game, &rom_set, romPath))
                return 1;
            Util::Config::MergeINISections(&s_runtime_config, fileConfigWithDefaults, fileConfig[game.name]);
        }

        // After the merge, so an explicit core option beats the on-disk Supermodel.ini
        LibretroConfigProvider::ApplyDrivingLayout(s_runtime_config);
        LibretroConfigProvider::ApplyCabinetLayout(s_runtime_config, game.inputs);
        LibretroConfigProvider::ApplyGunLayout(s_runtime_config,
            (game.inputs & (Game::INPUT_ANALOG_GUN1 | Game::INPUT_ANALOG_GUN2)) != 0,
            (game.inputs & Game::INPUT_ANALOG_JOYSTICK) != 0);
        s_runtime_config.Get("UpscaleMode").SetValue(g_options.upscale_mode);
        s_runtime_config.Get("New3DEngine").SetValue(g_options.renderer_3d == Renderer3D::New3D);
        s_runtime_config.Get("MultiTexture").SetValue(
            g_options.renderer_3d == Renderer3D::Legacy3D && g_options.legacy_multi_texture);
        s_runtime_config.Get("QuadRendering").SetValue(
            g_options.renderer_3d == Renderer3D::New3D && g_options.quad_rendering);
        s_runtime_config.Get("Supersampling").SetValue(g_options.supersampling);
        s_runtime_config.Get("NoWhiteFlash").SetValue(g_options.no_white_flash);
        // Sound emulation is fixed for the session: Model3 reads EmulateSound
        // when content starts (Sound Enable is restart-dependent).
        s_runtime_config.Get("EmulateSound").SetValue(g_options.sound_enable);
        // The drive board only generates force effects when Supermodel's
        // ForceFeedback is set; it reads this when the board is reset.
        s_runtime_config.Get("ForceFeedback").SetValue(g_options.force_feedback);
        // The network board is simulated, over the frontend's netpacket transport.
        s_runtime_config.Get("Network").SetValue(g_options.network_board);
        s_runtime_config.Get("NetworkCabinets").SetValue(g_options.network_cabinets);
        s_runtime_config.Get("CRTcolors").SetValue(
            g_options.renderer_3d == Renderer3D::New3D ? g_options.crt_colors : 0);
        s_runtime_config.Get("LegacySoundDSP").SetValue(g_options.legacy_sound_dsp);
        s_runtime_config.Get("MultiThreaded").SetValue(
            g_options.emulation_threading != EmulationThreading::SingleThread);
        s_runtime_config.Get("GPUMultiThreaded").SetValue(
            g_options.emulation_threading == EmulationThreading::MultiThreadedGPU);
        InfoLog("Libretro emulation threading: MultiThreaded=%d, GPUMultiThreaded=%d",
                s_runtime_config["MultiThreaded"].ValueAs<bool>(),
                s_runtime_config["GPUMultiThreaded"].ValueAs<bool>());

        const bool nativeTiming = g_options.av_timing_mode == AVTimingMode::Native57524Hz;
        m_frameRateMicroHz = LibretroTiming::FrameRateMicroHz(nativeTiming);
        m_audioFrameRemainder = 0;
        // Supermodel's RefreshRate and SoundFreq follow the timing mode
        const float framesPerSecond = static_cast<float>(GetFramesPerSecond());
        s_runtime_config.Get("RefreshRate").SetValue(framesPerSecond);
        s_runtime_config.Get("SoundFreq").SetValue(framesPerSecond);
        InfoLog("Libretro timing: %.6f Hz video, %u Hz audio", GetFramesPerSecond(),
                LibretroTiming::kAudioSampleRate);
    }

    if (Model3 || Inputs || Outputs)
    {
        ErrorLog("A Supermodel session is already active.");
        return 1;
    }

    aaValue   = s_runtime_config["Supersampling"].ValueAs<int>();
    CRTcolors = (CRTcolor)s_runtime_config["CRTcolors"].ValueAs<int>();   // 0 = None; was never read, left indeterminate
    upscaleMode = static_cast<UpscaleMode>(s_runtime_config["UpscaleMode"].ValueAs<int>());

    auto inputSystem = std::make_shared<CLibretroInputSystem>();
    auto inputs = std::make_unique<CInputs>(inputSystem);

    if (!inputs->Initialize())
    {
      ErrorLog("Failed to initialize input system.");
      return 1;
    }

    // Allocate crosshair object (Initialization deferred to InitRenderers)
    if (s_crosshair) delete s_crosshair;
    s_crosshair = new CCrosshair(s_runtime_config);

    auto model3 = std::make_unique<CModel3>(s_runtime_config);
    inputs->LoadFromConfig(s_runtime_config);

    // Fire up Supermodel
    m_inputSystem = std::move(inputSystem);
    Model3 = model3.release();
    Inputs = inputs.release();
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
    try {
        s_runtime_config.Get("WideBackground").SetValue(enabled && wideBackground);
    }
    catch (const std::range_error&) {
        s_runtime_config.Add("WideBackground").SetValue(enabled && wideBackground);
    }

    // Check if the value actually changed
    bool current_value = s_runtime_config["WideScreen"].ValueAsDefault<bool>(false);
    if (current_value == enabled) {
        // No change, skip reinitialization
        return;
    }

    try {
        s_runtime_config.Get("WideScreen").SetValue(enabled);
    }
    catch (const std::range_error&) {
        s_runtime_config.Add("WideScreen").SetValue(enabled);
    }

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
    auto* libretroInput = dynamic_cast<CLibretroInputSystem*>(m_inputSystem.get());
    if (libretroInput)
        libretroInput->SetServiceOnSticks(enabled);
}

// Re-applies the Driving Controls Layout to a running game: rewrite the gear/pedal
// mappings in the runtime config, then have Supermodel re-parse its input mappings, as
// it does when content is loaded. RetroArch's Restart (retro_reset) only resets the
// board, so without this a layout change needed the content to be closed and reloaded.
void LibretroWrapper::ApplyDrivingLayout()
{
    LibretroConfigProvider::ApplyDrivingLayout(s_runtime_config);
    if (!Inputs)
        return;

    const bool pauseThreads = Model3 && !paused;
    if (pauseThreads)
        Model3->PauseThreads();
    Inputs->LoadFromConfig(s_runtime_config);
    if (pauseThreads)
        Model3->ResumeThreads();
}

void LibretroWrapper::SetCrosshairs(unsigned mask)
{
    mask &= 3u;
    try {
        s_runtime_config.Get("Crosshairs").SetValue(static_cast<int>(mask));
    }
    catch (const std::range_error&) {
        s_runtime_config.Add("Crosshairs").SetValue(static_cast<int>(mask));
    }
}

void LibretroWrapper::SetNetworkBoard(bool connected)
{
    try {
        s_runtime_config.Get("Network").SetValue(connected);
    }
    catch (const std::range_error&) {
        s_runtime_config.Add("Network").SetValue(connected);
    }
}

void LibretroWrapper::SetNetworkCabinets(unsigned cabinets)
{
    cabinets = std::max(1u, std::min(17u, cabinets));
    try {
        s_runtime_config.Get("NetworkCabinets").SetValue(cabinets);
    }
    catch (const std::range_error&) {
        s_runtime_config.Add("NetworkCabinets").SetValue(cabinets);
    }
}

void LibretroWrapper::SetSoundVolume(int volume)
{
    s_runtime_config.Get("SoundVolume").SetValue(volume);
}

void LibretroWrapper::SetMusicVolume(int volume)
{
    s_runtime_config.Get("MusicVolume").SetValue(volume);
}
