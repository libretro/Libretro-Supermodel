#include <Supermodel.h>
#include <Model3/IEmulator.h>
#include <Model3/Model3.h>
#include "Graphics/Render3D.h"
#include <libretro.h>
#include "ROMSet.h"
#include <Inputs/Input.h>
#include "OSD/libretro/gl_api.h"
#include "LibretroTiming.h"

#ifndef LIBRETRO_WRAPPER_H
#define LIBRETRO_WRAPPER_H
#define EEPROM_SIZE   0x200
#define BACKUP_SIZE   0x20000
#define SAVE_RAM_SIZE (EEPROM_SIZE + BACKUP_SIZE)

Util::Config::Node DefaultConfig();

class LibretroWrapper
{
public:

    CInputs *Inputs = nullptr;
    GLuint m_frameTarget    = 0;    // frontend framebuffer of the current frame
    
    static std::string s_analysisPath;
    static std::string s_configFilePath;
    static std::string s_gameXMLFilePath;
    static std::string s_musicXMLFilePath;
    static std::string s_savePath;    // with the separator at the end, as the next
    static std::string s_assetsPath;
    
    LibretroWrapper();
    virtual ~LibretroWrapper();

    unsigned getXRes() const { return xRes; }
    unsigned getYRes() const { return yRes; }
    unsigned getXOffset() const { return xOffset; }
    unsigned getYOffset() const { return yOffset; }
    unsigned getTotalXRes() const { return totalXRes; }
    unsigned getTotalYRes() const { return totalYRes; }
    int getAaValue() const { return aaValue; }
    super_aa_t* getSuperAA() const { return superAA; }
    CRTcolor getCRTColors() const { return CRTcolors; }
    const Game &getGame() const { return game; }
    IEmulator* getEmulator() const { return Model3; }
    // Stop the board threads around anything that touches the machine's state from
    // outside of a frame. The sound board runs freely between frames.
    void PauseMachine();
    void ResumeMachine();
    void Reset();   // hard reset of the emulated machine (retro_reset)
    FrameTimings GetTimings() const;
    // Video cadence chosen when the content was loaded (Model 3 Timing Mode).
    double GetFramesPerSecond() const
    {
        return LibretroTiming::FramesPerSecond(m_frameRateMicroHz);
    }
    uint64_t GetFrameRateMicroHz() const { return m_frameRateMicroHz; }
    // Native timing was selected but Single Thread emulation forced 60 Hz.
    uint64_t GetLastEngineTicks() const { return lastEngineTicks; }
    uint64_t GetLastAudioSubmitTicks() const { return lastAudioSubmitTicks; }
    std::shared_ptr<CInputSystem> getInputSystem() const { return m_inputSystem; }
    retro_hw_render_callback getHwRender() const { return hw_render; }
    static const std::string& GetGameXMLPath() { return s_gameXMLFilePath; }
    void SetWidescreen(bool enabled, bool wideBackground = false);
    void setXRes(unsigned val) { xRes = val; }
    void setYRes(unsigned val) { yRes = val; }
    void setXOffset(unsigned val) { xOffset = val; }
    void setYOffset(unsigned val) { yOffset = val; }
    void setTotalXRes(unsigned val) { totalXRes = val; }
    void setTotalYRes(unsigned val) { totalYRes = val; }
    void setAaValue(int val) { aaValue = val; }
    void setSuperAA(super_aa_t* val) { superAA = val; }
    void setCRTColors(CRTcolor val) { CRTcolors = val; }
    void setHwRender(retro_hw_render_callback val) { hw_render = val; }
    static const std::string& GetAssetsPath() { return s_assetsPath; }
    void InitializePaths(const std::string& systemPath, const std::string& savePath);
    // viewWidth/Height: the 4:3 game area; outputWidth/Height: the whole frame (wider in
    // widescreen). The game area is centred in the frame.
    void UpdateScreenSize(unsigned viewWidth, unsigned viewHeight,
                          unsigned outputWidth, unsigned outputHeight);
    void SetServiceOnSticks(bool enabled);
    void ApplyDrivingLayout();
    void SetCrosshairs(unsigned mask);
    void SetNetworkBoard(bool connected);
    void SetNetworkCabinets(unsigned cabinets);
    void SetSoundVolume(int volume);
    void SetMusicVolume(int volume);
    int Emulate(const char* romPath);
    void SetFullScreenRefreshRate();
    int Supermodel(const Game &game, bool skipRender = false);
    void DestroyGLScreen();
    void PrintGLInfo(bool createScreen, bool infoLog, bool printExtensions);
    void SaveFrameBuffer(const std::string& file);
    void Screenshot();
    void TestPolygonHeaderBits(IEmulator *Emu);
    int SuperModelInit(const Game &game);
    void ShutDownSupermodel();
    bool InitRenderers();
    bool InitGL();
    // Returns the base-resolution frame resolved for Libretro submission
    void SetFrameTarget(GLuint fbo);    // call every frame, the frontend may cycle its framebuffers

private:
    uint64_t m_lastFrameTime = 0;
    uint64_t m_frameRateMicroHz = LibretroTiming::kDefaultFrameRateMicroHz;
    uint64_t m_audioFrameRemainder = 0;
    bool m_glObjectsReleased = false;      // DestroyGLScreen ran; InitRenderers re-uploads textures
    static const char* s_outputNames[];
    struct retro_hw_render_callback hw_render{};
    unsigned  xOffset, yOffset;                                         // offset of renderer output within OpenGL viewport
    unsigned  xRes, yRes;                                               // renderer output resolution (can be smaller than GL viewport)
    unsigned  totalXRes, totalYRes;                                     // total resolution (the whole GL viewport)
    int aaValue = 1;                                                    // default is 1 which is no aa
    CRTcolor CRTcolors;                                                 // default to no gamma/color adaption being done

    Game game;
    ROMSet rom_set;
    IEmulator *Model3 = nullptr;
    COutputs *Outputs = nullptr;
    super_aa_t* superAA = nullptr;      // &m_superAA while there are renderers
    render2d_t *Render2D = nullptr;     // &m_render2D
    super_aa_t m_superAA;
    render2d_t m_render2D;
    render3d_t *Render3D = nullptr;     // &m_render3D
    render3d_t m_render3D;
    std::string initialState;
    uint64_t    prevFPSTicks;
    unsigned    fpsFramesElapsed;
    bool        gameHasLightguns;
    bool        quit;
    bool        paused;
    char baseTitleStr[128];
    char titleStr[128];
    UpscaleMode upscaleMode;
    uint64_t       lastEngineTicks = 0;       // RunFrame/RenderFrame time of the last frame
    uint64_t       lastAudioSubmitTicks = 0;  // time spent handing that frame's audio over
    uint64_t perfCountPerFrame;
    uint64_t nextTime;

    std::shared_ptr<CInputSystem> m_inputSystem;

};

#endif
